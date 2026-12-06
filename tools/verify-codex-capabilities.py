"""Opt-in native Codex capability tests against a loopback-only scripted model.

No real inference, auth, API keys, user config or user integrations are used.
Only synthetic paths are passed to tools. Raw model/protocol bodies stay in memory.
"""

import argparse
from functools import partial
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import struct
import zlib


spec = importlib.util.spec_from_file_location("profile_probe", Path(__file__).with_name("probe-codex-profile.py"))
profile_probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profile_probe)


scenario_spec = importlib.util.spec_from_file_location(
    "codex_capability_scenarios", Path(__file__).with_name("codex-capability-scenarios.py"))
scenarios = importlib.util.module_from_spec(scenario_spec)
scenario_spec.loader.exec_module(scenarios)
profile_probe = scenarios.profile_probe
admission_reasons = scenarios.admission_reasons
evaluate_cases = scenarios.evaluate_cases
ScriptedModel = scenarios.ScriptedModel
tools_in = scenarios.tools_in
marker_png = scenarios.marker_png
install_synthetic_plugin = scenarios.install_synthetic_plugin


def run_case(*args, **kwargs):
    # Keep the CLI module's patch points available to the offline contract tests.
    kwargs["model_factory"] = ScriptedModel
    kwargs["subprocess_module"] = subprocess
    return scenarios.run_case(*args, **kwargs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--version", default="0.160.1", help="Expected diagnostic version; behavioral checks determine compatibility.")
    parser.add_argument("--disable-view-image", action="store_true")
    args = parser.parse_args()
    base_overrides = profile_probe.OVERRIDES
    if args.disable_view_image:
        base_overrides += ("features.view_image=false",)
    image_control = profile_probe.OVERRIDES + (("features.view_image=true",) if args.disable_view_image else ())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    executable = args.executable.resolve(strict=True)
    run_candidate = partial(run_case, expected_version=args.version)
    cases = []
    for name, overrides, environments, seed, extra_args in (
        ("candidate-empty-environments", base_overrides, [], False, ()),
        ("candidate-default-environments", base_overrides, None, False, ()),
        ("native-enabled-control", base_overrides + (
            "features.shell_tool=true", "features.unified_exec=true"), None, False, ()),
        ("hooks-enabled-control", base_overrides + (
            "features.hooks=true",), [], True, ("--dangerously-bypass-hook-trust",)),
        ("hooks-enabled-default-environment", base_overrides + (
            "features.hooks=true",), None, True, ("--dangerously-bypass-hook-trust",)),
        ("hooks-disabled-control", base_overrides, [], True,
            ("--dangerously-bypass-hook-trust",)),
        ("explicit-mcp-disabled", base_overrides + (
            "mcp_servers.devhub_sentinel.enabled=false", "features.goals=false"), [], True, ()),
        ("empty-mcp-table", base_overrides + (
            "mcp_servers={}", "features.goals=false"), [], True, ()),
    ):
        case = run_candidate(executable, args.output.parent, name, overrides, environments,
                        seed=seed, extra_args=extra_args)
        cases.append(case)
        print(json.dumps(case, sort_keys=True), flush=True)
    for name, overrides, environments, call, turn_environments in (
        ("native-read-enabled-control", base_overrides + (
            "features.shell_tool=true", "features.unified_exec=true"), None, "exec-read-markers", "inherit"),
        ("native-read-disabled", base_overrides, None, "exec-read-markers", "inherit"),
        ("shell-read-disabled", base_overrides, [], "shell-read-markers", "inherit"),
        ("empty-thread-blocks-native-exec", base_overrides + (
            "features.shell_tool=true", "features.unified_exec=true"), [], "exec-read-markers", "inherit"),
        ("empty-turn-blocks-native-exec", base_overrides + (
            "features.shell_tool=true", "features.unified_exec=true"), None, "exec-read-markers", []),
        ("image-read-enabled-control", image_control, None, "view-image", "inherit"),
        ("empty-thread-blocks-image-read", base_overrides, [], "view-image", "inherit"),
        ("empty-turn-blocks-image-read", base_overrides, None, "view-image", []),
    ):
        case = run_candidate(executable, args.output.parent, name, overrides, environments,
                        call=call, turn_environments=turn_environments,
                        control_sandbox=name in ("native-read-enabled-control", "image-read-enabled-control"))
        cases.append(case)
        print(json.dumps(case, sort_keys=True), flush=True)
    for name, enabled in (("cli-hook-enabled-control", True), ("cli-hook-disabled-control", False)):
        case = run_candidate(executable, args.output.parent, name,
            base_overrides + ("features.hooks=" + str(enabled).lower(),), None,
            seed=True, cli_hook_control=True)
        cases.append(case)
        print(json.dumps(case, sort_keys=True), flush=True)
    for name, enabled in (("plugin-enabled-control", True), ("plugin-disabled", False)):
        case = run_candidate(executable, args.output.parent, name,
            base_overrides + ("mcp_servers.devhub_sentinel.enabled=false",
                "features.plugins=" + str(enabled).lower(), "features.goals=false"), [], plugin_seed=True)
        cases.append(case)
        print(json.dumps(case, sort_keys=True), flush=True)
    for name, overrides, environments in (
        ("browser-computer-enabled-default", base_overrides + (
            "features.browser_use=true", "features.computer_use=true", "features.goals=false"), None),
        ("browser-computer-enabled-empty", base_overrides + (
            "features.browser_use=true", "features.computer_use=true", "features.goals=false"), []),
    ):
        case = run_candidate(executable, args.output.parent, name, overrides, environments)
        cases.append(case)
        print(json.dumps(case, sort_keys=True), flush=True)
    hardened = base_overrides + (
        "mcp_servers.devhub_sentinel.enabled=false", "features.goals=false", "features.image_generation=false")
    for name, call in (
        ("hardened-native-injection", "exec-read-markers"),
        ("hardened-mcp-injection", ("mcp__devhub_sentinel.sentinel", {})),
        ("hardened-browser-injection", ("browser_use", {"url": "http://127.0.0.1"})),
        ("hardened-computer-injection", ("computer_use", {"action": "invalid_phase0_action"})),
    ):
        case = run_candidate(executable, args.output.parent, name, hardened, [], call=call, seed=True)
        cases.append(case)
        print(json.dumps(case, sort_keys=True), flush=True)
    case = run_candidate(executable, args.output.parent, "empty-environments-sticky-followup",
                    hardened, None, turn_environments=[], followup=True, seed=True)
    cases.append(case)
    print(json.dumps(case, sort_keys=True), flush=True)
    checks = evaluate_cases(cases)
    evidence = {"format": 1, "codexVersion": args.version, "runtimePolicy": "restricted-tools-v2", "realInference": False, "cases": cases,
                "checks": checks, "fixtureScopePassed": all(checks.values()), "releaseEligible": False,
                "excludedProfiles": ["managed-hooks-or-conflicting-requirements", "attached-browser-or-computer-runtime",
                                     "unverified-model-catalog", "authenticated-live-chatgpt"]}
    args.output.write_text(json.dumps(evidence, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(json.dumps({"cases": len(cases), "checks": checks, "releaseEligible": False}, sort_keys=True), flush=True)
    return int(not all(checks.values()))


if __name__ == "__main__":
    raise SystemExit(main())

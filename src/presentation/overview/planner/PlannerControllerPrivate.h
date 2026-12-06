#pragma once

#include "PlannerController.h"
#include "PlannerTaskEditorPayload.h"
#include "../../../domain/planner/PlannerRules.h"

#include <QDate>
#include <QObject>
#include <array>

namespace devhub::presentation::overview::planner::planner_controller_detail {
inline const std::array<domain::planner::PlannerStatus, 5> Statuses{
    domain::planner::PlannerStatus::Backlog, domain::planner::PlannerStatus::Todo,
    domain::planner::PlannerStatus::InProgress, domain::planner::PlannerStatus::InReview,
    domain::planner::PlannerStatus::Done};

inline QString statusName(domain::planner::PlannerStatus status)
{ return domain::planner::plannerStatusName(status); }

inline QDate parseDate(const QVariant& value)
{ return PlannerTaskEditorPayload::parseDate(value); }

template <typename T>
QString errorText(const T& result)
{ return result.error().userMessage.isEmpty() ? QObject::tr("The Planner change could not be saved.") : result.error().userMessage; }
} // namespace devhub::presentation::overview::planner::planner_controller_detail

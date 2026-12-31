#include "skeet/rage/shot_log.hpp"

namespace skeet::rage {
// fix108: shot console logs removed at user request - the "#id" fire line,
// "#id HIT %d dmg" / MISS lines and the detailed/internal [rage] FIRE,
// RECORD and HIT variants no longer print anything. The call sites and
// signatures stay so firing/feedback flow is untouched; only the console
// output is gone.
void log_shot_fire(const ShotLogSettings&, misc::NormalLog&, const client::CommandFrame&,
                   const client::Command&, const TargetCandidate&, const AcquisitionEvaluation&,
                   std::int32_t, bool) {}

void log_shot_result(const ShotLogSettings&, misc::NormalLog&, const ShotRecordView&, bool,
                     std::uint32_t, std::int32_t, std::int32_t, std::int32_t) {}
} // namespace skeet::rage

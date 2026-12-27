#include "scheduler.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace betterflash::scheduler {
#include "adaptive.inc"

struct ReviewResult schedule(const double stability, const double difficulty, const int grade,
                             const double recallFraction, const double responseSeconds,
                             const int reviewCount, const Phase phase, const double readingBudgetSeconds)
{
    assert(std::isfinite(stability));
    assert(std::isfinite(difficulty));
    assert(std::isfinite(recallFraction));
    assert(std::isfinite(responseSeconds));
    assert(reviewCount >= 0);
    assert(grade >= 0 && grade <= 4);
    assert(phase == Phase::Learning || phase == Phase::Daily);
    assert(phase != Phase::Daily || reviewCount > 0);
    assert(std::isfinite(readingBudgetSeconds) && readingBudgetSeconds > 0);
    const struct ReviewResult result = adaptive(stability, difficulty, grade, recallFraction,
                                               responseSeconds, reviewCount, phase == Phase::Daily,
                                               readingBudgetSeconds);
    assert(std::isfinite(result.stability));
    assert(result.stability >= minimumStabilityDays && result.stability <= maximumStabilityDays);
    assert(result.difficulty >= 0.0 && result.difficulty <= 1.0);
    assert(result.interval >= minimumInterval && result.interval <= std::chrono::days{3650});
    return result;
}

}

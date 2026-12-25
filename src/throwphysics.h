#pragma once
#include "world.h"
namespace fps::detail {
struct ThrowCollider {
    Box box;
    bool body = false;
    Id player = 0;
};
std::vector<ThrowCollider> throwColliders(const Map &, const Snapshot &);
bool advanceThrowable(Throwable &, const SkillSpec &, const std::vector<ThrowCollider> &);
bool throwableOutOfBounds(const Map &, const Throwable &);
} // namespace fps::detail

#include "Owner.h"

#include "../runtime/RuntimeLight.h"

void Owner::add(RuntimeLight* const light) const {
    using Routing = RuntimeLight::Routing;
    light->owner = this;
    // A port can forward the same light again during update. Let the outer
    // dispatch run the next owner, including a bridge back to the same owner.
    if (light->routing != Routing::Idle) {
        light->routing = Routing::Forwarded;
        return;
    }

    // Bound per-frame work even for positions that would take millions of hops.
    constexpr unsigned maxHops = 1024;
    for (unsigned hop = 0; hop < maxHops; ++hop) {
        const float before = light->position;
        light->routing = Routing::Updating;
        light->owner->update(light);
        if (light->routing != Routing::Forwarded) {
            light->routing = Routing::Idle;
            return;
        }
        if (!(light->position < before)) break;
    }
    light->routing = Routing::Idle;
    light->isExpired = true;
    light->owner = nullptr;
    light->resetPixels();
}

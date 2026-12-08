#pragma once

#include "core/FrameData.hpp"

#include <string_view>

namespace prism::effects {

class IEffect {
public:
    virtual ~IEffect() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool isEnabled() const noexcept = 0;
    virtual void setEnabled(bool enabled) noexcept = 0;
    virtual void apply(core::VideoFrame& frame) const = 0;
};

}  // namespace prism::effects

#pragma once

#include "editor/Gui.h"
#include "editor/PassEditor.h"
#include "render/graph/RenderPass.h"
#include "render/graph/RenderPassOptions.h"

#include <type_traits>
#include <utility>

namespace pass_settings
{
template <auto Member, auto Draw, auto OnUpdate = nullptr>
constexpr RenderPass::SettingsBinding bind(std::string_view key)
{
    return [key]<class Pass, class Settings>(Settings Pass::*) -> RenderPass::SettingsBinding
    {
        return {
            .key = key,
            .apply =
                [](RenderPass& pass, const RenderPassOptions& options)
            {
                auto& typed = static_cast<Pass&>(pass);
                auto&      current = typed.*Member;
                const auto next    = options.get<Settings>(pass.getSettingsBinding().key);
                if (current == next)
                    return;

                if constexpr (requires { next.validate(); })
                    next.validate();
                if constexpr (std::is_member_function_pointer_v<decltype(OnUpdate)>)
                {
                    const auto previous = std::exchange(current, next);
                    (typed.*OnUpdate)(previous);
                }
                else
                {
                    current = next;
                    if constexpr (OnUpdate != nullptr)
                        typed.*OnUpdate = true;
                }
            },
            .drawEditor =
                [](const RenderPass&        pass,
                   const PassEditorContext& context,
                   Gui::Widgets&            widgets,
                   RenderPassOptions&       options)
            {
                const auto key    = pass.getSettingsBinding().key;
                auto       edited = options.get<Settings>(key);
                if (Draw(widgets, edited, static_cast<const Pass&>(pass), context))
                    options.set(key, edited);
            },
        };
    }(Member);
}
}  // namespace pass_settings

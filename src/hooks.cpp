#include "graft/hooks.hpp"

#include <memory>
#include <utility>
#include <vector>

#include "graft/scope.hpp"
#include "graft/state.hpp"

namespace graft {

void EffectEntry::run_destructor() {
  if (is_cleaned_up_) {
    return;
  }
  is_cleaned_up_ = true;
  if (current_body_.cleanup) {
    current_body_.cleanup();
  }
}

void EffectEntry::run() {
  EffectBody body = effect_body_();
  // The lists are compared, not the optionals around them: comparing
  // those makes the list's constraints depend on themselves.
  const bool is_due = !has_run_ || !dependencies_.has_value() ||
                      !previous_dependencies_.has_value() ||
                      *previous_dependencies_ != *dependencies_;
  previous_dependencies_ = dependencies_;
  if (!is_due) {
    return;
  }
  has_run_ = true;
  if (current_body_.cleanup) {
    current_body_.cleanup();
  }
  current_body_ = std::move(body);
  if (current_body_.run) {
    current_body_.run();
  }
}

namespace {

void register_effect(std::function<EffectBody()> effect_body,
                     std::optional<DependencyList> dependencies) {
  // The scope and hook index come from the ambient render pass.
  ComponentScope& scope = ComponentScope::current();
  const std::size_t hook_index = scope.next_hook_index();
  const auto entry =
      scope.use_hook<std::shared_ptr<EffectEntry>>(hook_index, [&scope] {
        auto allocated = std::make_shared<EffectEntry>();
        scope.effect_entries().push_back(allocated);
        return allocated;
      });
  entry->update(std::move(effect_body), std::move(dependencies));
}

}  // namespace

void use_effect(std::function<EffectBody()> effect_body, DependencyList dependencies) {
  register_effect(std::move(effect_body), std::move(dependencies));
}

void use_effect(std::function<EffectBody()> effect_body) {
  register_effect(std::move(effect_body), std::nullopt);
}

}  // namespace graft

#pragma once

#include <concepts>
#include <memory>
#include <optional>
#include <typeindex>
#include <utility>
#include <vector>

#include "graft/hooks.hpp"
#include "graft/scope.hpp"
#include "graft/state.hpp"

namespace graft {

namespace detail {

// The value from the first entry whose type matches ContextValue,
// or nothing when the entries hold none.
template <typename ContextValue>
std::optional<ContextValue> find_in_context_entries(const std::vector<ContextEntry>& entries) {
  for (const ContextEntry& entry : entries) {
    if (entry.value_type == typeid(ContextValue) && entry.value_storage != nullptr) {
      return *static_cast<const ContextValue*>(entry.value_storage.get());
    }
  }
  return std::nullopt;
}

}  // namespace detail

// Searches the inherited context entries and the parent chain upward,
// nearest first: the scope's inherited entries, then each ancestor's
// provided values followed by that ancestor's inherited entries.
// Returns the first provider's current value for ContextValue.
template <typename ContextValue>
std::optional<ContextValue> find_context_value(const ComponentScope& scope) {
  if (auto inherited_value =
          detail::find_in_context_entries<ContextValue>(scope.inherited_context());
      inherited_value.has_value()) {
    return inherited_value;
  }
  for (const ComponentScope* current = scope.parent(); current != nullptr;
       current = current->parent()) {
    if (const void* value = current->provided(typeid(ContextValue)); value != nullptr) {
      return *static_cast<const ContextValue*>(value);
    }
    if (auto inherited_value =
            detail::find_in_context_entries<ContextValue>(current->inherited_context());
        inherited_value.has_value()) {
      return inherited_value;
    }
  }
  return std::nullopt;
}

// Publishes this component's current value as the provider for
// ContextValue and returns it. Call at the top of the provider
// component's render: descendants read the value through the
// parent chain on their own renders.
template <typename ContextValue>
  requires std::copyable<ContextValue>
ContextValue provide_context(ComponentScope& scope, ContextValue value) {
  auto stored = std::make_shared<const ContextValue>(std::move(value));
  ContextValue provided = *stored;
  scope.provide(typeid(ContextValue), std::move(stored));
  return provided;
}

// Reads the value provided by the nearest provider above the
// calling component. Returns nothing when no provider of that
// type is mounted above. The value is re-read from the chain
// every render, so a provider's new value reaches the consumer
// on its next render. The hook must be called unconditionally,
// in the same order every render.
template <typename ContextValue>
  requires std::copyable<ContextValue>
std::optional<ContextValue> use_context() {
  ComponentScope& scope = current_scope();
  // The hook slot is consumed to keep hook order stable.
  scope.advance_hook_index();
  return find_context_value<ContextValue>(scope);
}

}  // namespace graft

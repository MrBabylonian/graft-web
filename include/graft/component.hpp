#pragma once

#include <concepts>
#include <functional>
#include <memory>
#include <type_traits>
#include <typeindex>
#include <typeinfo>
#include <utility>

#include "graft/node.hpp"

namespace graft {

// What tells two components apart: a position keeps its hook state
// only while the same component renders there. A helper that wraps
// different functions in one lambda makes them all one component;
// give their nodes different keys to keep them apart.
struct ComponentIdentity {
  std::type_index type;
  // Set for a plain function: two functions can share one type.
  const void* function{nullptr};

  bool operator==(const ComponentIdentity&) const = default;
};

// What a mounted component position needs from its component:
// re-render and produce a fresh Node tree.
class ComponentBase {
 public:
  virtual ~ComponentBase() = default;
  virtual Node render() = 0;
  [[nodiscard]] virtual ComponentIdentity identity() const = 0;
};

// The component object a callable runs inside.
template <typename CallableType>
class ComponentInstance : public ComponentBase {
 public:
  explicit ComponentInstance(CallableType callable) : callable_(std::move(callable)) {}

  Node render() override { return callable_(); }
  [[nodiscard]] ComponentIdentity identity() const override {
    if constexpr (std::is_pointer_v<CallableType>) {
      return {typeid(CallableType), reinterpret_cast<const void*>(callable_)};
    } else if constexpr (requires { callable_.target_type(); }) {
      // A std::function is whatever it holds.
      const auto* function = callable_.template target<Node (*)()>();
      return {callable_.target_type(),
              function != nullptr ? reinterpret_cast<const void*>(*function) : nullptr};
    } else {
      return {typeid(CallableType)};
    }
  }

 private:
  CallableType callable_;
};

// A component position whose render is the callable: how a function
// component is put into a tree. Lambdas and function pointers both
// work, and a lambda's captures are the component's props.
template <typename Body>
  requires std::invocable<Body&> && std::convertible_to<std::invoke_result_t<Body&>, Node>
Node component_of(Body body) {
  return Node{ComponentNode{.construct_component = [body] {
    return std::unique_ptr<ComponentBase>{std::make_unique<ComponentInstance<Body>>(body)};
  }}};
}

// A component position whose render is a plain function of its props.
// The props are copied into the call on every render.
template <typename Props>
class FunctionComponent final : public ComponentBase {
 public:
  FunctionComponent(Node (*render_function)(Props), Props props)
      : render_function_{render_function}, props_{std::move(props)} {}

  Node render() override { return render_function_(props_); }

  [[nodiscard]] ComponentIdentity identity() const override {
    return ComponentIdentity{typeid(Node (*)(Props)),
                             reinterpret_cast<const void*>(render_function_)};
  }

 private:
  Node (*render_function_)(Props);
  Props props_;
};

// A component position formed from a render function and its props.
// Reconciliation creates a fresh component object per pass and keeps
// the position's hooks while the identity is unchanged.
template <typename Props>
  requires std::copy_constructible<Props>
Node component(Node (*render_function)(Props), Props props) {
  return Node{ComponentNode{
      .construct_component = [render_function, props = std::move(props)] {
        return std::unique_ptr<ComponentBase>{
            std::make_unique<FunctionComponent<Props>>(render_function, props)};
      }}};
}

// The keyed form: the key goes through the same conversion as an
// element key.
template <typename Props, ValidKeyValue KeyValue>
  requires std::copy_constructible<Props>
Node component(Node (*render_function)(Props), Props props, KeyValue key) {
  Node node = component<Props>(render_function, std::move(props));
  std::get<ComponentNode>(node).key = normalize_key(key);
  return node;
}

}  // namespace graft
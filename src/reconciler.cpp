#include "graft/reconciler.hpp"

#include <algorithm>
#include <functional>
#include <ranges>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "graft/html_rules.hpp"
#include "graft/failure_reporter.hpp"
#include "graft/scheduler.hpp"
#include "graft/scope.hpp"
#include "hydration_cursor.hpp"

namespace graft {

namespace {

bool nodes_equal(const Node& left, const Node& right);

// value and checked are live state in a browser: the user changes
// them without the tree changing.
bool is_form_state(const Attribute& attribute) {
  return attribute.name == "value" || attribute.name == "checked";
}

bool has_form_state(const ElementNode& element_node) {
  return element_node.checked.has_value() ||
         std::ranges::any_of(element_node.attributes, is_form_state);
}

// Empties the element's ref, unless it has moved on to another
// element since.
void release_element_ref(const ElementNode& element_node, DomNodeId dom_node) {
  if (element_node.element_ref.has_value() && element_node.element_ref->get() == dom_node) {
    element_node.element_ref->set(std::nullopt);
  }
}

// An attribute with no value is a boolean one that is present.
std::expected<void, DomError> write_attribute(Dom& dom, DomNodeId dom_node,
                                              const Attribute& attribute) {
  return attribute.value.has_value()
             ? dom.set_attribute(dom_node, attribute.name, *attribute.value)
             : dom.set_boolean_attribute(dom_node, attribute.name, true);
}

// Writes the form state again once the children exist: the user may
// have changed it, and a select has no option to pick before then.
std::expected<void, DomError> apply_form_state(Dom& dom, const ElementNode& element_node,
                                               DomNodeId dom_node) {
  for (const Attribute& attribute : element_node.attributes) {
    if (!is_form_state(attribute)) {
      continue;
    }
    if (auto result = write_attribute(dom, dom_node, attribute); !result.has_value()) {
      return result;
    }
  }
  if (element_node.checked == false) {
    return dom.set_boolean_attribute(dom_node, "checked", false);
  }
  return {};
}

bool children_equal(const std::vector<Node>& left, const std::vector<Node>& right) {
  if (left.size() != right.size()) {
    return false;
  }
  for (std::size_t index = 0; index < left.size(); ++index) {
    if (!nodes_equal(left[index], right[index])) {
      return false;
    }
  }
  return true;
}

// True when patching the position again could change nothing: same
// kind, tag, attributes, key and text all the way down. Components
// never compare equal, nor do elements with handlers or form state:
// a component needs its render pass, handlers cannot be compared,
// and the user moves form state.
// One overload per node kind, so a new kind does not compile until
// it says when it is unchanged.
bool is_unchanged(const TextNode& left, const TextNode& right) {
  return left.text_content == right.text_content;
}

bool is_unchanged(const ElementNode& left, const ElementNode& right) {
  return left.tag_name == right.tag_name && left.namespace_uri == right.namespace_uri &&
         left.attributes == right.attributes && left.key == right.key &&
         left.element_ref == right.element_ref &&
         // Handlers cannot be compared, and a form control's state
         // moves without the tree: such an element is always walked.
         left.event_bindings.empty() && right.event_bindings.empty() && !has_form_state(left) &&
         !has_form_state(right) && children_equal(left.children, right.children);
}

bool is_unchanged(const ContextNode& left, const ContextNode& right) {
  return left.value_type == right.value_type && left.value_storage == right.value_storage &&
         children_equal(left.children, right.children);
}

// A component always gets its render pass, so hooks see fresh state.
bool is_unchanged(const ComponentNode&, const ComponentNode&) { return false; }

bool is_unchanged(const FragmentNode& left, const FragmentNode& right) {
  return left.key == right.key && children_equal(left.children, right.children);
}

bool is_unchanged(const PortalNode& left, const PortalNode& right) {
  return left.target == right.target && left.before == right.before &&
         left.content != nullptr && right.content != nullptr && nodes_equal(*left.content, *right.content);
}

bool is_unchanged(const SuspenseNode& left, const SuspenseNode& right) {
  return left.key == right.key && left.fallback != nullptr && right.fallback != nullptr &&
         nodes_equal(*left.fallback, *right.fallback) &&
         children_equal(left.children, right.children);
}

bool nodes_equal(const Node& left, const Node& right) {
  if (left.index() != right.index()) {
    return false;
  }
  return std::visit(
      [&right](const auto& left_node) {
        return is_unchanged(left_node,
                            std::get<std::decay_t<decltype(left_node)>>(right));
      },
      left);
}

std::expected<DomNodeId, DomError> create_element(
    Dom& dom, const ElementNode& element_node,
    const std::optional<std::string>& element_namespace) {
  auto element_result = dom.create_element(element_node.tag_name, element_namespace);
  if (!element_result.has_value()) {
    return element_result;
  }
  for (const Attribute& attribute : element_node.attributes) {
    if (!write_attribute(dom, *element_result, attribute).has_value()) {
      return std::unexpected{DomError{DomErrorKind::AttributeAssignmentFailed,
                                      "failed to set attribute " + attribute.name}};
    }
  }
  return *element_result;
}


// True when neither list carries keys, so positions can be paired
// front to back without a lookup.
bool is_positional_list(const std::vector<Node>& next_children,
                        const std::vector<std::unique_ptr<RealizedNode>>& previous_children) {
  return std::none_of(
             next_children.begin(), next_children.end(),
             [](const Node& node) {
               const auto* key = node.node_key();
               return key != nullptr && key->has_value();
             }) &&
         std::none_of(previous_children.begin(), previous_children.end(),
                      [](const std::unique_ptr<RealizedNode>& child) {
                        return child->key.has_value();
                      });
}

constexpr RealizedKind kind_of(const TextNode&) { return RealizedKind::Text; }
constexpr RealizedKind kind_of(const ElementNode&) { return RealizedKind::Element; }
constexpr RealizedKind kind_of(const ContextNode&) { return RealizedKind::Context; }
constexpr RealizedKind kind_of(const ComponentNode&) { return RealizedKind::Component; }
constexpr RealizedKind kind_of(const FragmentNode&) { return RealizedKind::Fragment; }
constexpr RealizedKind kind_of(const PortalNode&) { return RealizedKind::Portal; }
constexpr RealizedKind kind_of(const SuspenseNode&) { return RealizedKind::Suspense; }

RealizedKind kind_of_node(const Node& node) {
  return std::visit([](const auto& alternative) { return kind_of(alternative); }, node);
}

// The parser makes one text node of all the text in these elements,
// so markup holding more than one text, or a textarea's value, cannot
// be adopted one for one.
bool has_rewritable_text(const ElementNode& element_node,
                         const std::optional<std::string>& element_namespace) {
  if (takes_value_as_content(element_node.tag_name, element_namespace) &&
      std::ranges::find(element_node.attributes, "value", &Attribute::name) !=
          element_node.attributes.end()) {
    return true;
  }
  if (!is_text_only_element(element_node.tag_name, element_namespace) ||
      element_node.children.empty()) {
    return false;
  }
  return element_node.children.size() != 1 ||
         !std::holds_alternative<TextNode>(element_node.children.front());
}

// Marks which entries of a sequence of old positions (nullopt for
// a position that has none) belong to its longest strictly
// increasing run: those keep their dom place during a keyed move.
std::vector<bool> longest_increasing_run(const std::vector<std::optional<std::size_t>>& positions) {
  std::vector<std::size_t> tail_entries;
  std::vector<std::optional<std::size_t>> previous_entry(positions.size());
  for (std::size_t index = 0; index < positions.size(); ++index) {
    if (!positions[index].has_value()) {
      continue;
    }
    const auto insertion = std::lower_bound(
        tail_entries.begin(), tail_entries.end(), *positions[index],
        [&positions](std::size_t entry, std::size_t value) { return *positions[entry] < value; });
    if (insertion != tail_entries.begin()) {
      previous_entry[index] = *(insertion - 1);
    }
    if (insertion == tail_entries.end()) {
      tail_entries.push_back(index);
    } else {
      *insertion = index;
    }
  }
  std::vector<bool> in_run(positions.size(), false);
  if (tail_entries.empty()) {
    return in_run;
  }
  for (std::optional<std::size_t> entry = tail_entries.back(); entry.has_value();
       entry = previous_entry[*entry]) {
    in_run[*entry] = true;
  }
  return in_run;
}

}  // namespace

// ---- Reconciler -----------------------------------------------------------

namespace {


}  // namespace

Reconciler::~Reconciler() {
  // Cleanups run as the tree goes; what they queue waits until no
  // half-destroyed tree is left to render into.
  const Scheduler::Hold hold;
  root_.reset();
}

std::expected<DomNodeId, DomError> Reconciler::mount(Node node, DomNodeId parent) {
  if (root_) {
    return std::unexpected{DomError{DomErrorKind::AlreadyMounted, "reconciler is already mounted"}};
  }
  root_id_ = parent;
  // Effects run while the tree is still being built, so the state
  // they set renders once it is complete. Declared first: a failed
  // tree is torn down while still held.
  const Scheduler::Hold hold;
  auto root = std::make_unique<RealizedNode>();
  if (auto mount_result = mount_node(std::move(node), *root, Placement{parent, std::nullopt});
      !mount_result) {
    return std::unexpected{mount_result.error()};
  }
  root_ = std::move(root);
  return first_dom_node(*root_).value_or(root_id_);
}

std::expected<DomNodeId, DomError> Reconciler::hydrate(Node node, DomNodeId parent) {
  if (root_) {
    return std::unexpected{DomError{DomErrorKind::AlreadyMounted, "reconciler is already mounted"}};
  }
  root_id_ = parent;
  auto children_result = dom_.child_nodes(parent);
  if (!children_result.has_value()) {
    return std::unexpected{children_result.error()};
  }
  HydrationCursor cursor{.children = std::move(*children_result)};
  const Scheduler::Hold hold;
  auto root = std::make_unique<RealizedNode>();
  // Handlers already attached to adopted nodes would outlive a failed
  // hydration, so the half adopted markup comes out of the host.
  struct Discard {
    Reconciler* reconciler;
    RealizedNode* position;
    DomNodeId host;
    ~Discard() {
      if (reconciler == nullptr) {
        return;
      }
      (void)reconciler->detach_node(*position, false);
      (void)remove_all_children(reconciler->dom_, host);
    }
  } discard{this, root.get(), parent};
  std::expected<void, DomError> hydrate_result =
      mount_node(std::move(node), *root, Placement{parent, std::nullopt}, &cursor);
  if (hydrate_result.has_value() && !cursor.exhausted()) {
    hydrate_result = std::unexpected{DomError{
        DomErrorKind::HydrationMismatch, "the markup has more nodes than the app renders"}};
  }
  if (!hydrate_result.has_value()) {
    return std::unexpected{hydrate_result.error()};
  }
  discard.reconciler = nullptr;
  // The server's markers sit between the adopted nodes; they go when
  // the app does.
  for (const DomChild& child : cursor.children) {
    if (child.kind == DomChildKind::Comment) {
      marker_comments_.push_back(child.id);
    }
  }
  root_ = std::move(root);
  return first_dom_node(*root_).value_or(root_id_);
}

std::expected<DomNodeId, DomError> Reconciler::update(Node next_node) {
  if (!root_) {
    return std::unexpected{DomError{DomErrorKind::NotMounted, "reconciler is not mounted"}};
  }
  const Scheduler::Hold hold;
  if (auto reconcile_result = reconcile_node(next_node, *root_); !reconcile_result) {
    return std::unexpected{reconcile_result.error()};
  }
  return first_dom_node(*root_).value_or(root_id_);
}

std::expected<void, DomError> Reconciler::remove() {
  if (!root_) {
    return std::unexpected{DomError{DomErrorKind::NotMounted, "reconciler is not mounted"}};
  }
  const Scheduler::Hold hold;
  const auto detach_result = detach_node(*root_, false);
  for (const DomNodeId comment : marker_comments_) {
    // Already gone if the host was cleared since.
    (void)dom_.remove_child(root_id_, comment);
  }
  marker_comments_.clear();
  root_.reset();
  return detach_result;
}

RealizedNode& Reconciler::add_child(RealizedNode& owner) {
  owner.children.push_back(std::make_unique<RealizedNode>());
  owner.children.back()->parent = &owner;
  return *owner.children.back();
}

std::expected<void, DomError> Reconciler::place_node(DomNodeId node_id, Placement placement) {
  if (placement.before.has_value()) {
    return dom_.insert_child(placement.parent, node_id, placement.before);
  }
  return dom_.append_child(placement.parent, node_id);
}

std::expected<void, DomError> Reconciler::mount_node(Node node, RealizedNode& realized,
                                                 Placement placement, HydrationCursor* hydration) {
  // Takes out what was realized when mounting fails or throws, which
  // would otherwise stay in the host with no owner. Hydration clears
  // the whole host itself.
  struct Rollback {
    Reconciler* reconciler;
    RealizedNode* position;
    ~Rollback() {
      if (position != nullptr) {
        (void)reconciler->detach_node(*position, false);
        position->reset_content();
      }
    }
  } rollback{this, hydration == nullptr ? &realized : nullptr};
  auto result = realize_node(std::move(node), realized, placement, hydration);
  if (result.has_value()) {
    rollback.position = nullptr;
  }
  return result;
}

std::expected<void, DomError> Reconciler::realize_node(Node node, RealizedNode& realized,
                                                   Placement placement,
                                                   HydrationCursor* hydration) {
  if (const auto* text_node = std::get_if<TextNode>(&node)) {
    // The parser keeps no node for empty text, so an empty text node
    // is created and put in front of whatever the markup has next.
    // Non-empty text adopts the markup's node, replacing it when the
    // content differs.
    const DomChild* existing = nullptr;
    if (hydration != nullptr) {
      if (text_node->text_content.empty()) {
        if (const DomChild* following = hydration->peek(); following != nullptr) {
          placement.before = following->id;
        }
      } else {
        existing = hydration->take();
        if (existing == nullptr || existing->kind != DomChildKind::Text) {
          return std::unexpected{hydration_mismatch("text", existing)};
        }
        if (existing->text_content == text_node->text_content) {
          realized.dom_node = existing->id;
          realized.kind = RealizedKind::Text;
          realized.is_placed = true;
          realized.node_copy = std::move(node);
          return {};
        }
        placement.before = existing->id;
      }
    }
    auto text_result = dom_.create_text(text_node->text_content);
    if (!text_result.has_value()) {
      return std::unexpected{text_result.error()};
    }
    realized.dom_node = *text_result;
    if (auto place_result = place_node(realized.dom_node, placement); !place_result) {
      return place_result;
    }
    realized.kind = RealizedKind::Text;
    realized.is_placed = true;
    if (existing != nullptr) {
      if (auto remove_result = dom_.remove_child(placement.parent, existing->id); !remove_result) {
        return remove_result;
      }
    }
    realized.node_copy = std::move(node);
    return {};
  }

  if (const auto* element_node = std::get_if<ElementNode>(&node)) {
    // Hydrating adopts the markup's element and its children;
    // otherwise a new element is created and, once its children are
    // attached, placed.
    std::optional<HydrationCursor> child_cursor;
    const std::optional<std::string> element_namespace = resolve_namespace(
        element_node->tag_name, element_node->namespace_uri, inherited_namespace(realized));
    if (hydration != nullptr) {
      const DomChild* existing = hydration->take();
      if (existing == nullptr || existing->kind != DomChildKind::Element ||
          !is_tag(existing->tag_name, element_node->tag_name)) {
        return std::unexpected{hydration_mismatch("<" + element_node->tag_name + ">", existing)};
      }
      auto children_result = dom_.child_nodes(existing->id);
      if (!children_result.has_value()) {
        return std::unexpected{children_result.error()};
      }
      // Such text is written afresh; it has no handlers to keep.
      if (has_rewritable_text(*element_node, element_namespace)) {
        if (auto clear_result = remove_all_children(dom_, existing->id); !clear_result) {
          return clear_result;
        }
      } else {
        child_cursor = HydrationCursor{.children = std::move(*children_result)};
      }
      realized.dom_node = existing->id;
    } else {
      auto element_result = create_element(dom_, *element_node, element_namespace);
      if (!element_result.has_value()) {
        return std::unexpected{element_result.error()};
      }
      realized.dom_node = *element_result;
    }
    realized.kind = RealizedKind::Element;
    realized.is_placed = hydration != nullptr;
    realized.key = element_node->key;
    realized.binding_root = binding_root_above(realized).value_or(realized.dom_node);
    realized.children_namespace =
        namespace_for_children(element_node->tag_name, element_namespace);
    if (element_node->element_ref.has_value()) {
      element_node->element_ref->set(realized.dom_node);
    }
    // The children attach to the new element while it is still
    // detached, so the host sees the finished subtree once.
    if (auto children_result = mount_children(element_node->children, realized,
                                              Placement{realized.dom_node, std::nullopt},
                                              child_cursor.has_value() ? &*child_cursor : nullptr);
        !children_result) {
      return children_result;
    }
    if (child_cursor.has_value() && !child_cursor->exhausted()) {
      return std::unexpected{DomError{DomErrorKind::HydrationMismatch,
                                      "the markup has more nodes inside <" + element_node->tag_name +
                                          "> than the app renders"}};
    }
    if (hydration == nullptr) {
      if (auto place_result = place_node(realized.dom_node, placement); !place_result) {
        return place_result;
      }
      realized.is_placed = true;
    }
    if (auto state_result = apply_form_state(dom_, *element_node, realized.dom_node);
        !state_result) {
      return state_result;
    }
    if (auto binding_result =
            events_.bind(realized.dom_node, *realized.binding_root, element_node->event_bindings);
        !binding_result) {
      return binding_result;
    }
    realized.node_copy = std::move(node);
    return {};
  }

  if (const auto* fragment_node = std::get_if<FragmentNode>(&node)) {
    realized.kind = RealizedKind::Fragment;
    realized.key = fragment_node->key;
    if (auto children_result =
            mount_children(fragment_node->children, realized, placement, hydration);
        !children_result) {
      return children_result;
    }
    realized.node_copy = std::move(node);
    return {};
  }

  if (std::holds_alternative<ContextNode>(node)) {
    realized.kind = RealizedKind::Context;
    // Store the node before mounting its children so they see its
    // value while they mount.
    realized.node_copy = std::move(node);
    const ContextNode& context_node = std::get<ContextNode>(realized.node_copy);
    if (auto children_result =
            mount_children(context_node.children, realized, placement, hydration);
        !children_result) {
      return children_result;
    }
    return {};
  }

  if (const auto* component_node = std::get_if<ComponentNode>(&node)) {
    realized.kind = RealizedKind::Component;
    realized.key = component_node->key;
    realized.component_scope = std::make_unique<ComponentScope>(
        component_node->construct_component(),
        [this](ComponentScope& scope) -> std::expected<Node, DomError> {
          auto render_result = rerender_component(scope);
          if (!render_result.has_value()) {
            return std::unexpected{render_result.error()};
          }
          if (RealizedNode* position = scope.realized(); position != nullptr) {
            // Reconcile the fresh render into the component's single
            // child position so the dom reflects the new state. A
            // suspended render has nothing to show yet: the position
            // keeps its previous output.
            if (!render_result->suspended) {
              if (auto reconcile_result = reconcile_single_child(render_result->tree, *position);
                  !reconcile_result) {
                return std::unexpected{reconcile_result.error()};
              }
            }
            if (auto state_result = reapply_form_state_around(*position); !state_result) {
              return std::unexpected{state_result.error()};
            }
            // The render may have changed which components below the
            // nearest boundary are suspended.
            if (RealizedNode* boundary = nearest_suspense(*position); boundary != nullptr) {
              if (auto refresh_result = refresh_suspense(*boundary); !refresh_result) {
                return std::unexpected{refresh_result.error()};
              }
            }
          }
          return std::move(render_result->tree);
        });
    realized.component_scope->set_realized(&realized);
    const EnclosingScopeContext enclosing = enclosing_scope_context(realized);
    realized.component_scope->set_parent(enclosing.scope);
    realized.component_scope->set_dom(&dom_);
    realized.component_scope->set_inherited_context(std::move(enclosing.inherited_context));
    auto render_result = render_component(*realized.component_scope);
    if (!render_result.has_value()) {
      return std::unexpected{render_result.error()};
    }
    if (auto mount_result = mount_node(std::move(render_result->tree), add_child(realized),
                                       placement, hydration);
        !mount_result) {
      return mount_result;
    }
    realized.node_copy = std::move(node);
    return {};
  }

  if (std::holds_alternative<SuspenseNode>(node)) {
    return mount_suspense(std::move(node), realized, placement, hydration);
  }

  if (const auto* portal_node = std::get_if<PortalNode>(&node)) {
    realized.kind = RealizedKind::Portal;
    realized.portal = PortalTarget{portal_node->target, portal_node->before};
    if (auto mount_result =
            mount_node(portal_node->content ? Node{*portal_node->content} : Node{TextNode{}},
                       add_child(realized),
                       Placement{portal_node->target, portal_node->before});
        !mount_result) {
      return mount_result;
    }
    realized.node_copy = std::move(node);
    return {};
  }

  return std::unexpected{DomError{DomErrorKind::ElementCreationFailed, "unknown node kind"}};
}

std::expected<void, DomError> Reconciler::mount_children(std::span<const Node> children,
                                                     RealizedNode& owner, Placement placement,
                                                     HydrationCursor* hydration) {
  for (const Node& child : children) {
    if (auto mount_result = mount_node(child, add_child(owner), placement, hydration);
        !mount_result) {
      return mount_result;
    }
  }
  return {};
}

std::expected<void, DomError> Reconciler::detach_node(RealizedNode& realized,
                                                  bool host_removes_subtree) {
  // A portal's content lives in the portal host, outside whatever
  // element is being removed around the portal.
  const bool descendants_follow_host =
      realized.kind != RealizedKind::Portal &&
      (host_removes_subtree || realized.kind == RealizedKind::Element);
  // Content waiting in a boundary's offscreen host was never in the
  // host; dropping the parent takes it along.
  const bool content_is_waiting = shows_fallback(realized);
  // A node that will not go must not keep the rest in the page: the
  // first failure is reported after everything has been tried.
  std::expected<void, DomError> outcome{};
  for (const std::unique_ptr<RealizedNode>& child : realized.children) {
    const bool follows_host =
        descendants_follow_host || (content_is_waiting && child == realized.children.front());
    if (auto detach_result = detach_node(*child, follows_host); !detach_result && outcome) {
      outcome = detach_result;
    }
  }

  if (realized.kind == RealizedKind::Element) {
    events_.forget(realized.dom_node);
    // Clear the element ref the element installed while it was mounted:
    // after removal the handle points at nothing.
    if (const auto* element_node = std::get_if<ElementNode>(&realized.node_copy)) {
      release_element_ref(*element_node, realized.dom_node);
    }
  }
  if (owns_dom_node(realized) && realized.is_placed && !host_removes_subtree) {
    if (auto remove_result = dom_.remove_child(dom_parent(realized, root_id_), realized.dom_node);
        !remove_result && outcome) {
      outcome = remove_result;
    }
  }
  realized.is_placed = false;
  // Emptied, whatever the dom said: nothing may treat it as mounted.
  realized.kind = RealizedKind::Unmounted;
  realized.children.clear();
  realized.component_scope.reset();
  realized.suspense.reset();
  return outcome;
}

std::expected<void, DomError> Reconciler::replace_node(const Node& next_node, RealizedNode& realized) {
  const Placement placement{dom_parent(realized, root_id_), next_anchor(realized)};
  const auto detach_result = detach_node(realized, false);
  realized.reset_content();
  if (!detach_result) {
    return detach_result;
  }
  return mount_node(next_node, realized, placement);
}

std::expected<void, DomError> Reconciler::reconcile_node(const Node& next_node, RealizedNode& realized) {
  if (!realized.needs_patch && realized.kind != RealizedKind::Unmounted &&
      nodes_equal(next_node, realized.node_copy)) {
    return {};
  }
  realized.needs_patch = true;
  auto result = patch_node(next_node, realized);
  realized.needs_patch = !result.has_value();
  return result;
}

std::expected<void, DomError> Reconciler::patch_node(const Node& next_node, RealizedNode& realized) {

  // The Dom has no text setter, so changed text, a kind change, and
  // a different element, context or host replace the position.
  bool needs_replacement =
      kind_of_node(next_node) != realized.kind || realized.kind == RealizedKind::Text;
  if (!needs_replacement) {
    if (const auto* next_element = std::get_if<ElementNode>(&next_node)) {
      const auto& previous_element = std::get<ElementNode>(realized.node_copy);
      needs_replacement = previous_element.tag_name != next_element->tag_name ||
                          previous_element.namespace_uri != next_element->namespace_uri;
    } else if (const auto* next_context = std::get_if<ContextNode>(&next_node)) {
      needs_replacement =
          std::get<ContextNode>(realized.node_copy).value_type != next_context->value_type;
    } else if (const auto* next_portal = std::get_if<PortalNode>(&next_node)) {
      needs_replacement = realized.portal->target != next_portal->target ||
                          realized.portal->before != next_portal->before;
    }
  }
  // A new key is a new thing at this position, whatever its kind.
  if (const std::optional<std::string>* next_key = next_node.node_key(); next_key != nullptr) {
    needs_replacement = needs_replacement || *next_key != realized.key;
  }
  if (needs_replacement) {
    return replace_node(next_node, realized);
  }

  if (const auto* next_element = std::get_if<ElementNode>(&next_node)) {
    const auto& previous_element = std::get<ElementNode>(realized.node_copy);
    if (auto attribute_result = patch_attributes(previous_element, *next_element, realized.dom_node);
        !attribute_result) {
      return attribute_result;
    }
    if (previous_element.element_ref != next_element->element_ref) {
      release_element_ref(previous_element, realized.dom_node);
      if (next_element->element_ref.has_value()) {
        next_element->element_ref->set(realized.dom_node);
      }
    }
    // Recorded as soon as the dom has it, so a failure below does not
    // leave the next patch comparing against what is gone.
    realized.node_copy = next_node;
    realized.key = next_element->key;
    if (auto children_result = reconcile_children(next_element->children, realized);
        !children_result) {
      return children_result;
    }
    if (auto state_result = apply_form_state(dom_, *next_element, realized.dom_node);
        !state_result) {
      return state_result;
    }
    return events_.bind(realized.dom_node, *realized.binding_root,
                        next_element->event_bindings);
  }

  if (const auto* next_component = std::get_if<ComponentNode>(&next_node)) {
    // The same component keeps its hook state, and the new closure
    // carries the parent's current props. Another one must not find
    // these hooks.
    std::unique_ptr<ComponentBase> component = next_component->construct_component();
    if (!realized.component_scope->is_same_component(*component)) {
      return replace_node(next_node, realized);
    }
    realized.component_scope->replace_component(std::move(component));
    auto render_result = rerender_component(*realized.component_scope);
    if (!render_result.has_value()) {
      return std::unexpected{render_result.error()};
    }
    if (!render_result->suspended) {
      if (auto child_result = reconcile_single_child(render_result->tree, realized); !child_result) {
        return child_result;
      }
    }
    realized.key = next_component->key;
    realized.node_copy = next_node;
    return {};
  }

  if (const auto* next_fragment = std::get_if<FragmentNode>(&next_node)) {
    if (auto children_result = reconcile_children(next_fragment->children, realized);
        !children_result) {
      return children_result;
    }
    realized.key = next_fragment->key;
    realized.node_copy = next_node;
    return {};
  }

  if (std::holds_alternative<ContextNode>(next_node)) {
    // Store the next node before reconciling its children so a
    // changed value is visible to the child pass.
    realized.node_copy = next_node;
    const ContextNode& context_node = std::get<ContextNode>(realized.node_copy);
    if (auto children_result = reconcile_children(context_node.children, realized);
        !children_result) {
      return children_result;
    }
    return {};
  }

  if (std::holds_alternative<SuspenseNode>(next_node)) {
    return reconcile_suspense(next_node, realized);
  }

  if (const auto* next_portal = std::get_if<PortalNode>(&next_node)) {
    realized.node_copy = next_node;
    return reconcile_single_child(next_portal->content ? *next_portal->content : Node{TextNode{}},
                                  realized);
  }

  return std::unexpected{DomError{DomErrorKind::ElementCreationFailed, "unknown node kind"}};
}

std::expected<void, DomError> Reconciler::reapply_form_state_around(const RealizedNode& position) {
  for (const RealizedNode* ancestor = position.parent; ancestor != nullptr;
       ancestor = ancestor->parent) {
    if (ancestor->kind != RealizedKind::Element) {
      continue;
    }
    // Empty while the element is still being mounted: it applies its
    // own state once its children are in.
    const auto* element_node = std::get_if<ElementNode>(&ancestor->node_copy);
    if (element_node == nullptr) {
      continue;
    }
    if (auto state_result = apply_form_state(dom_, *element_node, ancestor->dom_node);
        !state_result) {
      return state_result;
    }
  }
  return {};
}

std::expected<void, DomError> Reconciler::reconcile_single_child(const Node& next_node,
                                                             RealizedNode& owner) {
  if (owner.children.empty()) {
    return mount_node(next_node, add_child(owner), child_placement(owner, root_id_));
  }
  return reconcile_node(next_node, *owner.children.front());
}

std::expected<void, DomError> Reconciler::patch_attributes(const ElementNode& previous_element,
                                                       const ElementNode& next_element,
                                                       DomNodeId dom_node) {
  for (const Attribute& attribute : previous_element.attributes) {
    const bool still_present = std::any_of(
        next_element.attributes.begin(), next_element.attributes.end(),
        [&attribute](const Attribute& candidate) { return candidate.name == attribute.name; });
    if (!still_present) {
      if (auto remove_result =
              dom_.set_boolean_attribute(dom_node, attribute.name, false);
          !remove_result) {
        return remove_result;
      }
    }
  }
  for (const Attribute& attribute : next_element.attributes) {
    const auto previous_iterator = std::find_if(
        previous_element.attributes.begin(), previous_element.attributes.end(),
        [&attribute](const Attribute& candidate) { return candidate.name == attribute.name; });
    if (previous_iterator == previous_element.attributes.end() ||
        previous_iterator->value != attribute.value) {
      if (auto set_result = write_attribute(dom_, dom_node, attribute); !set_result) {
        return set_result;
      }
    }
  }
  return {};
}

std::expected<void, DomError> Reconciler::reconcile_children(const std::vector<Node>& next_children,
                                                         RealizedNode& owner) {
  if (!is_positional_list(next_children, owner.children)) {
    return reconcile_keyed_children(next_children, owner);
  }

  const std::size_t overlap = std::min(next_children.size(), owner.children.size());
  for (std::size_t index = 0; index < overlap; ++index) {
    if (auto patch_result = reconcile_node(next_children[index], *owner.children[index]);
        !patch_result) {
      return patch_result;
    }
  }
  std::expected<void, DomError> detach_outcome{};
  for (std::size_t index = overlap; index < owner.children.size(); ++index) {
    if (auto detach_result = detach_node(*owner.children[index], false);
        !detach_result && detach_outcome) {
      detach_outcome = detach_result;
    }
  }
  owner.children.resize(overlap);
  if (!detach_outcome) {
    return detach_outcome;
  }
  if (overlap == next_children.size()) {
    return {};
  }
  const Placement placement = child_placement(owner, root_id_);
  return mount_children(std::span<const Node>{next_children}.subspan(overlap), owner, placement,
                        nullptr);
}

// Keyed: match by key, patch the matches in place, mount the new,
// detach the unmatched old, then move only the positions that fall
// outside the longest run already in the right relative order.
std::expected<void, DomError> Reconciler::reconcile_keyed_children(
    const std::vector<Node>& next_children, RealizedNode& owner) {
  const auto key_of = [](const Node& node) -> std::optional<std::string> {
    const std::optional<std::string>* key = node.node_key();
    return key != nullptr ? *key : std::nullopt;
  };

  // Which old position each next child matches, if any. The old
  // positions are listed per key, last first, so that duplicates and
  // unkeyed ones are matched front to back.
  std::unordered_map<std::optional<std::string>, std::vector<std::size_t>> positions_of_key;
  for (std::size_t old_index = owner.children.size(); old_index-- > 0;) {
    positions_of_key[owner.children[old_index]->key].push_back(old_index);
  }
  std::vector<bool> matched(owner.children.size(), false);
  std::vector<std::optional<std::size_t>> match_of(next_children.size());
  for (std::size_t next_index = 0; next_index < next_children.size(); ++next_index) {
    const auto positions = positions_of_key.find(key_of(next_children[next_index]));
    if (positions == positions_of_key.end() || positions->second.empty()) {
      continue;
    }
    const std::size_t old_index = positions->second.back();
    positions->second.pop_back();
    matched[old_index] = true;
    match_of[next_index] = old_index;
  }

  // Unmatched old positions go first; the matched ones stay in old
  // order, numbered by their rank among the survivors, so the move
  // check compares like with like.
  std::vector<std::unique_ptr<RealizedNode>> old_children = std::move(owner.children);
  owner.children.clear();
  std::vector<std::size_t> rank_of_old(old_children.size(), 0);
  std::expected<void, DomError> detach_outcome{};
  for (std::size_t old_index = 0; old_index < old_children.size(); ++old_index) {
    if (!matched[old_index]) {
      if (auto detach_result = detach_node(*old_children[old_index], false);
          !detach_result && detach_outcome) {
        detach_outcome = detach_result;
      }
      continue;
    }
    rank_of_old[old_index] = owner.children.size();
    owner.children.push_back(std::move(old_children[old_index]));
  }
  if (!detach_outcome) {
    return detach_outcome;
  }

  const Placement placement = child_placement(owner, root_id_);
  std::vector<std::unique_ptr<RealizedNode>> final_children(next_children.size());
  std::vector<std::optional<std::size_t>> old_rank(next_children.size());
  // Until the new list is settled, what this pass mounted is taken out
  // again if it fails or throws, so nothing is left untracked. The
  // survivors stay where they were.
  struct Abandon {
    Reconciler* reconciler;
    std::vector<std::unique_ptr<RealizedNode>>* mounted;
    ~Abandon() {
      if (mounted == nullptr) {
        return;
      }
      for (const std::unique_ptr<RealizedNode>& child : *mounted) {
        if (child) {
          (void)reconciler->detach_node(*child, false);
        }
      }
    }
  } abandon{this, &final_children};
  for (std::size_t next_index = 0; next_index < next_children.size(); ++next_index) {
    if (match_of[next_index].has_value()) {
      const std::size_t rank = rank_of_old[*match_of[next_index]];
      old_rank[next_index] = rank;
      if (auto patch_result = reconcile_node(next_children[next_index], *owner.children[rank]);
          !patch_result) {
        return patch_result;
      }
    } else {
      auto child = std::make_unique<RealizedNode>();
      child->parent = &owner;
      if (auto mount_result = mount_node(next_children[next_index], *child, placement);
          !mount_result) {
        return mount_result;
      }
      final_children[next_index] = std::move(child);
    }
  }
  abandon.mounted = nullptr;
  for (std::size_t next_index = 0; next_index < next_children.size(); ++next_index) {
    if (match_of[next_index].has_value()) {
      final_children[next_index] = std::move(owner.children[*old_rank[next_index]]);
    }
  }
  owner.children = std::move(final_children);

  // Walk back to front so each position is placed before the one
  // already settled after it.
  const std::vector<bool> stays = longest_increasing_run(old_rank);
  std::optional<DomNodeId> anchor = placement.before;
  for (std::size_t index = owner.children.size(); index-- > 0;) {
    RealizedNode& child = *owner.children[index];
    if (!stays[index]) {
      std::vector<DomNodeId> nodes;
      collect_dom_nodes(child, nodes);
      for (auto node = nodes.rbegin(); node != nodes.rend(); ++node) {
        if (auto place_result = place_node(*node, Placement{placement.parent, anchor});
            !place_result) {
          return place_result;
        }
        anchor = *node;
      }
    } else if (const auto first = first_dom_node(child); first.has_value()) {
      anchor = first;
    }
  }
  return {};
}

std::expected<Reconciler::ComponentRender, DomError> Reconciler::rerender_component(ComponentScope& scope) {
  if (const RealizedNode* current_position = scope.realized(); current_position != nullptr) {
    scope.set_inherited_context(enclosing_context(*current_position));
  }
  return render_component(scope);
}

std::expected<Reconciler::ComponentRender, DomError> Reconciler::render_component(ComponentScope& scope) {
  const bool was_suspended = scope.pending_work().has_value();
  auto render_result = scope.render_pass();
  if (!render_result.has_value()) {
    return std::unexpected{render_result.error()};
  }
  if (!scope.pending_work().has_value()) {
    if (was_suspended) {
      // The component stopped waiting without the pending work
      // completing, e.g. because its state changed.
      release_pending_work(scope);
    }
    return ComponentRender{.tree = std::move(*render_result), .suspended = false};
  }
  if (auto register_result = register_pending_work(scope, *scope.pending_work()); !register_result) {
    return std::unexpected{register_result.error()};
  }
  return ComponentRender{.tree = std::move(*render_result), .suspended = true};
}

EventOutcome Reconciler::dispatch_event(std::string_view event_name, DomNodeId target,
                                    Event event) {
  return events_.dispatch(event_name, target, std::move(event));
}

}  // namespace graft

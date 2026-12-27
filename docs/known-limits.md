# Known limits

1. **Nothing awaits async work for you.** `PendingWork` is the building
   block: a component calls `suspend(pending_work)`, and the code doing
   the work calls `complete()`. A boundary waits for as long as
   `complete()` is not called.
2. **Hydration: a client may not suspend over server content.** When the
   server rendered a boundary's children, the client's first render of
   them must not suspend. It renders nothing, so the server's markup has
   no owner: hydration fails with `HydrationMismatch` and the app can
   mount fresh.
3. **No streaming server render.** `render_to_string` is synchronous: a
   boundary with pending work renders its fallback.
4. **Hydration adopts, it does not patch.** Attributes of an adopted
   element stay as the server wrote them. Element shape, tag names and
   text are checked; text that differs is replaced.
5. **One element handles an event.** The nearest element, from the target
   upwards, with a handler for the event type runs it. Handlers further
   up do not also run. For an event that does not bubble (`focus`,
   `mouseleave`, ...) only the target's own handlers run.
6. **Failure reporting.** The callback runs before the abort for
   `std::terminate` (an uncaught exception, or a direct call). It also
   hears failures with no caller to return them to. `assert` and
   `std::abort` do not go through it. In a wasm build an exception that
   leaves `main()`, a first mount included, reaches the page as a
   JavaScript error instead.
7. **Updating or removing the app.** Event handlers and effect bodies may
   do either. Render functions and effect cleanups must not: they run
   while the tree is being walked.
8. **Passive listeners.** The passive flag is recorded but not applied.
9. **What makes two components the same.** The callable's type, plus the
   address for a plain function. A helper that wraps different functions
   in one lambda gives them one type: set different keys on their nodes.
   A hook that finds another type in its slot throws `std::logic_error`.
10. **A throwing render or effect.** The exception goes to whoever started
    the work: `mount`, `update` or the event. From a browser event or
    animation frame it goes to the failure callback and the program calls
    abort, though the browser still delivers later events. What a failed
    first mount had already rendered stays on the page. While another
    exception is unwinding, queued renders wait for the next event or
    update. Work started by a destructor cannot reach a caller: what it
    throws ends in the failure callback. A JavaScript error passes to the
    page and is not reported.
11. **Mounting into SVG.** Namespaces come from the app's own tree. A
    portal or mount whose target is an SVG element creates HTML elements
    unless they declare the namespace.
12. **`foreignObject` behind a component.** `graft-transpile` writes the
    SVG namespace on markup passed to a component inside `<svg>`, so a
    component that wraps it in `foreignObject` still gets SVG elements.
13. **Context from markup.** `use_context` reads what components provide
    with `provide_context`, not the values of the `Provide` markup node.
14. **Tables.** An HTML parser adds `<tbody>` around rows written straight
    inside `<table>`, so hydrating such a server render fails. Write the
    `<tbody>` yourself.
15. **Portals under a waiting boundary.** A portal's content stays on the
    page, showing its last output, while its boundary shows the fallback.

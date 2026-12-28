# NAMING — Graft Web (project layer)

This file extends the global `NAMING.md`.
It overrides nothing about *choosing* names. It only fixes casing for C++,
which the global file does not cover. Where this file and the global file
conflict on a name choice, the global file wins.

## 1. Casing — C++ conventions

| Element | Case | Example |
|---|---|---|
| Types, classes, structs, enums, namespaces | `PascalCase` | `Dom`, `EventHandler`, `DomErrorKind`, `graft` |
| Functions and methods | `snake_case` | `create_element`, `set_attribute`, `target_value` |
| Variables, fields, parameters, locals | `snake_case` | `tag_name`, `attribute_value`, `handler_callable` |
| Constants | `SCREAMING_SNAKE_CASE`, unit in the name | `MAX_PAYLOAD_BYTES` |
| Files | `snake_case` | `dom.hpp`, `graft_transpile` (see note) |
| `enum class` members | `PascalCase` | `DomErrorKind::NodeNotFound` |
| Template type parameters | Single letter only for the conventional roles | `T`, `E`, `K`, `V`, `I`, `F` |

- File names mirror their primary export: `dom.hpp` for `Dom`,
  `event.hpp` for `Event` and `make_handler`, `node.hpp` for `Node`.
- The transpiler binary is `graft-transpile`; its source directory is
  `tools/graft-transpile`. Hyphens in the binary name are a package
  convention, not an identifier.
- Component functions invoked as capitalised markup tags are the one
  exception: their names are `PascalCase` to match the tag, with the
  matching `<TagName>Props` type, so `@markup{<Counter />}` calls
  `Node Counter(CounterProps props)`. All other functions stay `snake_case`.
- Private members use `private:` sections. No leading underscore.

## 2. Name choice — global NAMING.md

- Intention-revealing names only. No single-letter identifiers outside the
  template-parameter roles above. Loop variables are `index`, error
  bindings are `error`, event parameters are `event`.
- Spell out acronyms as words: `HttpRequest`, not `HTTPRequest` (the
  `HTTP`, `API`, `URL`, `JSON`, `SQL`, `CLI`, `ID` spelling exception in
  the global file still applies).
- Banned abbreviations: `val`, `cb`, `ctx`, `err`, `resp`, `cfg`,
  `attr`, `fn`, `hdlr`, `tmp`. Embind's `val` type name is a library
  name and is exempt; a local variable named `val` is not.
- Banned vague suffixes: `Util`, `Helper`, `Manager`, `Processor`,
  `Handler` except where the type really handles messages (`EventHandler`).
  Allowed suffixes: `Service`, `Repository`, `Pipeline`, `Strategy`,
  `Client`, `Storage`, `Producer`, `Consumer`, `Worker`, `Builder`,
  `Factory`, `Adapter`, `Gateway`.
- Methods are verbs or verb phrases. Boolean predicates start with
  `is_`, `has_`, `should_`, or `can_`. No `and` in function names.
- No Hungarian notation, no type-suffixed names, no bare
  `data`, `info`, `item`, `thing`, or `stuff`.

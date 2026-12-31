# Graft Web

A C++ component framework: function components, hooks,
declarative markup via the `graft-transpile` transpiler, and a
reconciling virtual DOM over an abstract `Dom` interface.

What it does not do yet is in `docs/known-limits.md`.

## Build (native)

```sh
cmake --preset native
cmake --build --preset native
ctest --test-dir build/native --output-on-failure
```

The same tests under AddressSanitizer and UBSan, which catch lifetime
errors the plain build lets through:

```sh
cmake --preset native-asan
cmake --build --preset native-asan
ctest --preset native-asan --output-on-failure
```

## Build (wasm)

Requires Emscripten SDK (`em++`, `EMSDK` set):

```sh
export EMSDK=/usr/lib/emscripten
export PATH=/usr/lib/emscripten:$PATH
cmake --preset wasm
cmake --build --preset wasm
```

The wasm preset builds the Embind `Dom`, its browser test and the
examples. The browser tests then run with:

```sh
npm install
npx playwright install chromium
npx playwright test
```

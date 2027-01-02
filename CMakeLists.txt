cmake_minimum_required(VERSION 3.24)
project(graft-web CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(GRAFT_BUILD_TESTS "Build native tests" ON)
option(GRAFT_ENABLE_EMBIND "Build the Embind Dom implementation (wasm only)" OFF)

add_library(graft
  src/mounted_app.cpp
  src/reconciler.cpp
  src/reconciler_suspense.cpp
  src/realized_tree.cpp
  src/error.cpp
  src/fetch.cpp
  src/hooks.cpp
  src/failure_reporter.cpp
  src/event_delegator.cpp
  src/render.cpp
  src/scheduler.cpp
  src/scope.cpp
  src/server_renderer.cpp
  src/transport.cpp)
target_include_directories(graft PUBLIC include)
target_compile_features(graft PUBLIC cxx_std_23)
if(EMSCRIPTEN)
  # Emscripten leaves C++ exceptions off: a throw then ends the module
  # before any C++ code, the failure reporter included, can see it.
  target_compile_options(graft PUBLIC "-fwasm-exceptions")
  target_link_options(graft PUBLIC "-fwasm-exceptions")
endif()

add_library(graft_transpile_core
  tools/graft-transpile/markup_parser.cpp
  tools/graft-transpile/transpiler.cpp)
target_include_directories(graft_transpile_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(graft_transpile_core PUBLIC graft)

add_executable(graft-transpile tools/graft-transpile/main.cpp)
target_link_libraries(graft-transpile PRIVATE graft_transpile_core)
# In the wasm build the transpiler runs under node and must see real
# host paths; NODERAWFS bypasses the emulated filesystem for direct
# host file access.
if(CMAKE_CROSSCOMPILING)
  target_link_options(graft-transpile PRIVATE "SHELL:-sNODERAWFS=1")
endif()

# A wasm module that a browser page loads as an ES module and starts.
function(graft_add_browser_module module_name)
  add_executable(${module_name} ${ARGN})
  target_link_libraries(${module_name} PRIVATE graft_embind_dom)
  set_target_properties(${module_name} PROPERTIES
    OUTPUT_NAME ${module_name}
    SUFFIX ".js")
  target_link_options(${module_name} PRIVATE
    "SHELL:-sUSE_PTHREADS=0"
    "SHELL:-sMODULARIZE=1"
    "SHELL:-sEXPORT_ES6=1"
    "SHELL:-sEXPORTED_RUNTIME_METHODS=callMain")
endfunction()

# A browser module whose component source uses @markup{}: the transpiler
# rewrites a generated copy into the build directory before compilation.
# It runs as a host binary when one is available; in a wasm-only build it
# runs through node against the wasm module built alongside.
function(graft_add_transpiled_browser_module module_name component_source main_source)
  set(generated_source "${CMAKE_CURRENT_BINARY_DIR}/${module_name}_gen.cpp")
  get_filename_component(component_directory "${component_source}" DIRECTORY)
  if(CMAKE_CROSSCOMPILING)
    set(transpile_command
      node "${CMAKE_CURRENT_BINARY_DIR}/graft-transpile.js"
      "${component_source}" "${generated_source}")
  else()
    set(transpile_command graft-transpile "${component_source}" "${generated_source}")
  endif()
  add_custom_command(
    OUTPUT "${generated_source}"
    COMMAND ${transpile_command}
    DEPENDS graft-transpile "${component_source}"
    COMMENT "Transpiling ${component_source}")
  graft_add_browser_module(${module_name} "${generated_source}" "${main_source}")
  target_include_directories(${module_name} PRIVATE "${component_directory}")
endfunction()

if(GRAFT_ENABLE_EMBIND)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
    message(WARNING "GRAFT_ENABLE_EMBIND is set but the target is not Emscripten; "
                    "the Embind Dom implementation is not built")
  else()
    add_library(graft_embind_dom src/embind_dom.cpp src/fetch_browser.cpp)
    target_link_libraries(graft_embind_dom PUBLIC graft)
    # Embind's val/emval runtime lives in this system library.
    target_link_options(graft_embind_dom PUBLIC "SHELL:-lembind")

    # Browser worker transport and the worker module entry point; only
    # wasm builds see these files.
    add_library(graft_embind_worker src/worker_browser.cpp)
    target_link_libraries(graft_embind_worker PUBLIC graft)
    target_link_options(graft_embind_worker PUBLIC "SHELL:-lembind")

    function(graft_add_worker_module module_name)
      add_executable(${module_name} ${ARGN})
      target_link_libraries(${module_name} PRIVATE graft_embind_worker)
      set_target_properties(${module_name} PROPERTIES
        OUTPUT_NAME ${module_name}
        SUFFIX ".mjs")
      target_link_options(${module_name} PRIVATE
        "SHELL:-sUSE_PTHREADS=0"
        "SHELL:-sMODULARIZE=1"
        "SHELL:-sEXPORT_ES6=1"
        "SHELL:-sEXPORTED_RUNTIME_METHODS=callMain")
    endfunction()

    # The Embind Dom test is a wasm module loaded by a real browser
    # (Playwright/Chromium); Emscripten's node shell has no DOM.
    graft_add_browser_module(embind_dom_test tests/embind_dom_test.cpp)

    # The failure example: failures from a handler and from a render,
    # reported through a custom callback.
    graft_add_browser_module(failure_example examples/failure/main.cpp)

    # The Counter example: its component source uses @markup{}, so the
    # transpiler rewrites a generated copy into the build directory.
    graft_add_transpiled_browser_module(counter_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/counter/counter.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/counter/main.cpp")

    # The component tags example: two sibling component tags, each
    # with its own hook state.
    graft_add_transpiled_browser_module(component_tags_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/component_tags/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/component_tags/main.cpp")

    # The event data example: handlers report keyboard, mouse and form
    # event fields through component state.
    graft_add_transpiled_browser_module(event_data_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/event_data/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/event_data/main.cpp")

    # The directives example: conditionals, loops, fragments, portals,
    # suspense and element refs in one @markup block.
    graft_add_transpiled_browser_module(directives_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/directives/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/directives/main.cpp")

    # The passive listeners example: builder-API only (element().event
    # with the passive flag, portal()), so a plain browser module.
    graft_add_browser_module(passive_listeners_example
      examples/passive_listeners/main.cpp)

    # The hydration example: server-renders in wasm, lets the browser
    # parse the markup, then hydrates it.
    graft_add_browser_module(hydration_example examples/hydration/main.cpp)

    # The suspense example: a boundary that shows its fallback until a
    # button finishes the pending work, mounted and hydrated.
    graft_add_browser_module(suspense_example examples/suspense/main.cpp)

    # The router example: links and the current route drive the view.
    graft_add_browser_module(router_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/router/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/router/main.cpp")

    # The workers example: the Fibonacci service runs in a real worker
    # module while the component accepts ticks on the main thread.
    graft_add_worker_module(fib_worker
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/workers/fib_worker.cpp")
    graft_add_transpiled_browser_module(workers_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/workers/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/workers/main.cpp")
    target_link_libraries(workers_example PRIVATE graft_embind_worker)
    target_include_directories(fib_worker PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/workers")
    target_include_directories(workers_example PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/workers")

    # The fetch example: an effect starts a fetch task and cancels it
    # when the request changes.
    graft_add_transpiled_browser_module(fetch_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/fetch/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/fetch/main.cpp")

    # The async example: use_task over fetch inside one Suspense
    # boundary, with the mode driving the dependency.
    graft_add_transpiled_browser_module(async_example
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/async/components.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/async/main.cpp")
  endif()
endif()

if(GRAFT_BUILD_TESTS)
  find_package(GTest REQUIRED)
  enable_testing()
  add_executable(graft_tests
    tests/async_hook_test.cpp
    tests/worker_service_test.cpp
    tests/worker_hook_test.cpp
    tests/mounted_app_test.cpp
    tests/builder_test.cpp
    tests/dom_test.cpp
    tests/event_dispatch_test.cpp
    tests/event_test.cpp
    tests/fetch_test.cpp
    tests/hooks_test.cpp
    tests/hydration_test.cpp
    tests/node_test.cpp
    tests/failure_reporter_test.cpp
    tests/reconciler_test.cpp
    tests/router_test.cpp
    tests/runtime_test.cpp
    tests/server_renderer_test.cpp
    tests/suspense_test.cpp
    tests/task_test.cpp
    tests/transpiler_test.cpp)
  target_link_libraries(graft_tests PRIVATE graft_transpile_core GTest::gtest_main)
  add_test(NAME graft_tests COMMAND graft_tests)
  add_test(NAME graft_transpile_cli
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_test.sh $<TARGET_FILE:graft-transpile>)
endif()

// The Fibonacci worker module entry point: runs the shared service
// inside the worker module built by graft_add_worker_module.
#include "fib_service.hpp"
#include "graft/worker_browser.hpp"

int main() {
  graft::run_worker_service<FibonacciService, FibRequest, FibResult>();
  return 0;
}

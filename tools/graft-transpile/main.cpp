#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "tools/graft-transpile/transpiler.hpp"

int main(int argc, char* argv[]) {
  if (argc != 3) {
    std::cerr << "usage: graft-transpile <input-file> <output-file>\n";
    return 2;
  }

  const std::string input_path{argv[1]};
  const std::string output_path{argv[2]};

  std::error_code filesystem_error;
  if (!std::filesystem::is_regular_file(input_path, filesystem_error)) {
    std::cerr << "cannot read input file: " << input_path << '\n';
    return 1;
  }

  std::ifstream input_stream{input_path, std::ios::binary};
  if (!input_stream) {
    std::cerr << "cannot read input file: " << input_path << '\n';
    return 1;
  }
  const std::string source{std::istreambuf_iterator<char>{input_stream},
                           std::istreambuf_iterator<char>{}};
  if (input_stream.bad()) {
    std::cerr << "cannot read input file: " << input_path << '\n';
    return 1;
  }

  const graft::transpile::Transpiler transpiler;
  const auto transpiled = transpiler.transpile(source);
  if (!transpiled.has_value()) {
    std::cerr << "graft-transpile: " << transpiled.error().message() << '\n';
    return 3;
  }

  std::ofstream output_stream{output_path, std::ios::binary};
  if (!output_stream) {
    std::cerr << "cannot write output file: " << output_path << '\n';
    return 1;
  }
  output_stream << *transpiled;
  output_stream.flush();
  if (!output_stream) {
    std::cerr << "cannot write output file: " << output_path << '\n';
    return 1;
  }
  return 0;
}

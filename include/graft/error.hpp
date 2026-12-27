#pragma once

#include <exception>
#include <string>
#include <utility>

namespace graft {

enum class DomErrorKind {
  ElementCreationFailed,
  NodeNotFound,
  AttributeAssignmentFailed,
  ChildRemovalFailed,
  HistoryOperationFailed,
  HydrationMismatch,
  InvalidSuspend,
  AlreadyMounted,
  NotMounted
};

class DomError final : public std::exception {
 public:
  DomError(DomErrorKind kind, std::string message)
      : kind_(kind), message_(std::move(message)) {}

  [[nodiscard]] DomErrorKind kind() const noexcept { return kind_; }
  [[nodiscard]] const std::string& message() const noexcept { return message_; }
  [[nodiscard]] const char* what() const noexcept override;

 private:
  DomErrorKind kind_;
  std::string message_;
};

enum class TranspileErrorKind {
  UnexpectedToken,
  UnterminatedTag,
  UnsupportedAttribute,
  UnterminatedExpression,
  UnterminatedString,
  DuplicateAttribute,
  UnsupportedTag
};

class TranspileError final : public std::exception {
 public:
  TranspileError(TranspileErrorKind kind, std::string message)
      : kind_(kind), message_(std::move(message)) {}

  [[nodiscard]] TranspileErrorKind kind() const noexcept { return kind_; }
  [[nodiscard]] const std::string& message() const noexcept { return message_; }
  [[nodiscard]] const char* what() const noexcept override;

 private:
  TranspileErrorKind kind_;
  std::string message_;
};

}  // namespace graft

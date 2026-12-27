#include "graft/transport.hpp"

#include <algorithm>
#include <utility>

namespace graft {
namespace detail {

void send_over_connection(ClientSharedState& shared, Envelope envelope) {
  auto connection_it = shared.connections.find(envelope.connection_id);
  if (connection_it == shared.connections.end()) {
    return;
  }
  if (connection_it->second->on_output) {
    connection_it->second->on_output(std::move(envelope));
  }
}

std::uint64_t ensure_client_connection(ClientSharedState& shared, std::uint64_t client_id) {
  auto existing = shared.client_connection.find(client_id);
  if (existing != shared.client_connection.end()) {
    return existing->second;
  }
  if (shared.sharing == WorkerSharing::Shared && !shared.connections.empty()) {
    const std::uint64_t shared_connection_id = shared.connections.begin()->first;
    shared.client_connection[client_id] = shared_connection_id;
    return shared_connection_id;
  }
  // A new worker: Dedicated, or the first client of a Shared one.
  const std::uint64_t connection_id = shared.next_connection_id++;
  auto connection = shared.transport->spawn(
      shared.service_type, shared.sharing,
      [&shared, connection_id](Envelope output) { route_worker_output(shared, std::move(output)); });
  shared.connections.emplace(connection_id, std::move(connection));
  shared.client_connection[client_id] = connection_id;
  return connection_id;
}

void release_client_connection(ClientSharedState& shared, std::uint64_t client_id) {
  auto connection_it = shared.client_connection.find(client_id);
  if (connection_it == shared.client_connection.end()) {
    return;
  }
  const std::uint64_t connection_id = connection_it->second;
  shared.client_connection.erase(connection_it);
  const bool still_used = std::ranges::any_of(
      shared.client_connection,
      [connection_id](const auto& entry) { return entry.second == connection_id; });
  if (!still_used) {
    // Nothing uses this connection any more: terminate the worker.
    shared.connections.erase(connection_id);
  }
}

void route_worker_output(ClientSharedState& shared, Envelope output) {
  if (!shared.on_output) {
    return;
  }
  if (output.connection_id == 0) {
    // Broadcast: every live client receives it.
    for (const auto& [client_id, connection_id] : shared.client_connection) {
      (void)connection_id;
      shared.on_output(client_id, output);
    }
    return;
  }
  auto client_it = std::ranges::find_if(
      shared.client_connection,
      [connection_id = output.connection_id](const auto& entry) {
        return entry.second == connection_id;
      });
  if (client_it != shared.client_connection.end()) {
    shared.on_output(client_it->first, output);
  }
}

}  // namespace detail

}  // namespace graft

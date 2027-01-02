#include "graft/transport.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace graft {
namespace detail {

void send_over_connection(ClientSharedState& shared, Envelope envelope) {
  auto connection_it = shared.connections.find(envelope.connection_id);
  if (connection_it == shared.connections.end() || !connection_it->second ||
      !connection_it->second->send) {
    return;
  }
  connection_it->second->send(std::move(envelope));
}

std::uint64_t ensure_client_connection(const std::shared_ptr<ClientSharedState>& shared,
                                       std::uint64_t client_id) {
  auto existing = shared->client_connection.find(client_id);
  if (existing != shared->client_connection.end()) {
    return existing->second;
  }
  if (shared->sharing == WorkerSharing::Shared && !shared->connections.empty()) {
    const std::uint64_t shared_connection_id = shared->connections.begin()->first;
    shared->client_connection[client_id] = shared_connection_id;
    return shared_connection_id;
  }
  // A new worker: Dedicated, or the first client of a Shared one.
  std::weak_ptr<ClientSharedState> weak_shared = shared;
  auto connection = shared->transport->spawn(
      shared->service_type, shared->sharing,
      [weak_shared](Envelope output) {
        const auto live_shared = weak_shared.lock();
        if (live_shared) {
          route_worker_output(*live_shared, std::move(output));
        }
      });
  if (!connection) {
    // A failed spawn (no builder registered) is not a connection: record
    // nothing, so the next send retries the spawn instead of reusing a
    // cached null. Connection id 0 is the no-connection sentinel and
    // send_over_connection drops envelopes carrying it.
    return 0;
  }
  const std::uint64_t connection_id = shared->next_connection_id++;
  shared->connections.emplace(connection_id, std::move(connection));
  shared->client_connection[client_id] = connection_id;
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
  if (output.client_id != 0) {
    auto client_it = shared.client_connection.find(output.client_id);
    if (client_it == shared.client_connection.end()) {
      return;
    }
    if (output.connection_id != 0 && output.connection_id != client_it->second) {
      return;
    }
    shared.on_output(output.client_id, std::move(output));
    return;
  }
  if (output.connection_id != 0) {
    return;
  }
  // Broadcast: snapshot the live client ids first, then re-check each
  // one before delivery so a listener disconnecting a client mid-broadcast
  // does not deliver to it.
  std::vector<std::uint64_t> live_client_ids;
  live_client_ids.reserve(shared.client_connection.size());
  for (const auto& entry : shared.client_connection) {
    live_client_ids.push_back(entry.first);
  }
  for (const std::uint64_t client_id : live_client_ids) {
    if (shared.client_connection.find(client_id) == shared.client_connection.end()) {
      continue;
    }
    shared.on_output(client_id, output);
  }
}

}  // namespace detail

}  // namespace graft

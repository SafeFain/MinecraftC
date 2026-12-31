#pragma once

#include <memory>

namespace Plugins {
struct ContentState;
const ContentState& content();
}

using WorldContentSnapshot = std::shared_ptr<const Plugins::ContentState>;

// Explicit snapshots own their definitions across async jobs and store copies.
// The default view follows the client's startup registry (built-ins in standalone).
class ContentContext {
public:
    ContentContext() = default;
    ContentContext(WorldContentSnapshot snapshot) : m_snapshot(std::move(snapshot)) {}
    const Plugins::ContentState& state() const {
        return m_snapshot ? *m_snapshot : Plugins::content();
    }
private:
    WorldContentSnapshot m_snapshot;
};

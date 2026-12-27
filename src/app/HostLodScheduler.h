#pragma once

#include "network/LodProtocol.h"
#include <future>
#include <vector>

class DimensionManager;
class GuestRegistry;
class SaveStore;
class ThreadPool;
struct LanPlayerRuntime;
struct WorldMetadata;
namespace Lan { class Host; }

// Room-scoped jobs. Workers receive only copied terrain inputs and store paths.
class HostLodScheduler {
public:
    static void request(LanPlayerRuntime& guest, const Lan::LodUpdate& request);
    void poll(GuestRegistry& guests, Lan::Host& host, ThreadPool& workers,
              const DimensionManager& dimensions, const SaveStore* primary, const WorldMetadata& metadata);
    void clear() { jobs.clear(); lastPeer = 0; }
    size_t pending() const { return jobs.size(); }

private:
    struct Job {
        uint64_t peer, epoch, revision, subscription;
        DimensionId dimension;
        LodTileKey key;
        std::future<Lan::Bytes> result;
    };
    std::vector<Job> jobs;
    uint64_t lastPeer = 0;
};

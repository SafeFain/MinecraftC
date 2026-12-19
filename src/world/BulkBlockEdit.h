#pragma once

#include "Config.h"
#include "world/BlockEdit.h"
#include "threading/ThreadPool.h"

#include <chrono>
#include <future>
#include <tuple>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <utility>
#include <vector>

// Groups are indivisible (for example, both halves of a bed). The caller
// supplies a repeatable, read-only description by group ordinal. Only the
// current slice and one look-ahead group are resident. Each successful slice
// publishes one transaction through World::BlockEditBatch.
class BulkBlockEdit {
public:
    using Write=BlockEdit;
    using Group = std::vector<Write>;
    using Source = std::function<void(size_t,Group&)>;
    enum class Result { Pending, Blocked, Complete };

    BulkBlockEdit(size_t groups, Source source)
        : m_count(groups), m_source(std::move(source)) {}

    size_t completed() const { return m_cursor; }
    size_t remaining() const { return m_count-m_cursor; }

    template<class WorldType>
    Result step(WorldType& world, size_t limit=Config::BULK_EDIT_SLICE) {
        return stepImpl(world,nullptr,limit);
    }

    template<class WorldType>
    Result step(WorldType& world, ThreadPool& workers,size_t limit=Config::BULK_EDIT_SLICE) {
        return stepImpl(world,&workers,limit);
    }

private:
    // Each worker owns an immutable input range. It cannot read the current
    // world or call the source, which may depend on a main-thread selection.
    static Group coalesce(Group writes) {
        const auto less=[](const Write& a,const Write& b) {
            const auto& p=a.position;
            const auto& q=b.position;
            return std::tie(p.x,p.y,p.z)<std::tie(q.x,q.y,q.z);
        };
        std::stable_sort(writes.begin(),writes.end(),less);
        size_t kept=0;
        for(const auto& write:writes) {
            if(!kept || writes[kept-1].position!=write.position)++kept;
            writes[kept-1]=write;
        }
        writes.resize(kept);
        return writes;
    }

    template<class WorldType>
    Result stepImpl(WorldType& world,ThreadPool* workers,size_t limit) {
        if(!remaining())return Result::Complete;
        if(!limit)return Result::Pending;
        limit=std::min(limit,Config::BULK_EDIT_SLICE);
        auto batch=world.beginBlockEditBatch(BlockEditMode::Bulk);
        size_t groups=0;
        if(!m_jobs.empty()) {
            for(auto& job:m_jobs)
                if(job.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
                    return Result::Pending;
            auto ready=std::exchange(m_jobs,{});
            groups=std::exchange(m_staged,0);
            // Later ranges win duplicate positions, regardless of job order.
            for(auto& job:ready)
                for(const auto& write:job.get())batch.setBlock(write.position,write.block);
        } else {
            Group slice;
            auto next=std::exchange(m_group,{});
            while(groups<remaining() && slice.size()<limit) {
                if(next.empty()) {
                    m_source(m_cursor+groups,next);
                    if(next.empty() || next.size()>Config::BULK_EDIT_SLICE)
                        throw std::invalid_argument("Invalid bulk edit group size");
                }
                // One indivisible group may exceed a caller's smaller limit.
                if(!slice.empty() && next.size()>limit-slice.size()) {
                    m_group=std::move(next);
                    break;
                }
                slice.insert(slice.end(),next.begin(),next.end());
                ++groups;
                next.clear();
            }
            constexpr size_t minimumRange=1024;
            const auto parts=workers?std::min(workers->threadCount(),slice.size()/minimumRange):size_t(0);
            if(parts>1) {
                std::vector<std::future<Group>> jobs;
                jobs.reserve(parts);
                for(size_t i=0;i<parts;++i) {
                    Group input(slice.begin()+i*slice.size()/parts,slice.begin()+(i+1)*slice.size()/parts);
                    jobs.push_back(workers->enqueue([input=std::move(input)]() mutable {
                        return coalesce(std::move(input));
                    }));
                }
                m_staged=groups;
                m_jobs=std::move(jobs);
                return Result::Pending;
            }
            for(const auto& write:slice)batch.setBlock(write.position,write.block);
        }
        if(!batch.commit()) {
            m_group.clear();
            return Result::Blocked;
        }
        m_cursor+=groups;
        return remaining()?Result::Pending:Result::Complete;
    }

    size_t m_staged=0;
    std::vector<std::future<Group>> m_jobs;
    size_t m_count;
    Source m_source;
    size_t m_cursor=0;
    Group m_group;
};

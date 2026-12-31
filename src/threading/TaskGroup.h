#pragma once

#include "threading/ThreadPool.h"

#include <condition_variable>
#include <memory>
#include <mutex>

// Only the owning thread submits work and starts a drain. Copies made by
// std::function and the priority queue share a single completion ticket.
class TaskGroup {
    struct Ticket {
        explicit Ticket(TaskGroup& owner) : group(owner) {
            std::lock_guard lock(group.m_mutex);
            ++group.m_pending;
        }
        ~Ticket() {
            std::lock_guard lock(group.m_mutex);
            if (--group.m_pending == 0) group.m_idle.notify_all();
        }
        TaskGroup& group;
    };
public:
    ~TaskGroup() { wait(); }

    void submit(ThreadPool& pool, std::function<void()> task, int priority = 0) {
        pool.enqueuePriority([ticket = std::make_shared<Ticket>(*this),
                              task = std::move(task)]() mutable {
            // Release captures before the ticket even when the task throws.
            auto completion = std::move(ticket);
            auto run = std::move(task);
            run();
        }, priority);
    }

    void wait() {
        std::unique_lock lock(m_mutex);
        m_idle.wait(lock, [this] { return m_pending == 0; });
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_idle;
    size_t m_pending = 0;
};

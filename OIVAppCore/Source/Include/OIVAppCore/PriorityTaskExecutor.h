#pragma once

#include <condition_variable>
#include <functional>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <mutex>

#include "Task.h"
#include <LLUtils/Thread.h>

template <typename Request, typename Response>
class PriorityTaskExecutor
{
  public:

    using ProcessFn = std::function<Response(const Request&)>;
    using TaskType  = Task<Response>;

    explicit PriorityTaskExecutor(size_t threadCount, ProcessFn process) : fProcess(std::move(process))
    {
        fWorkers.reserve(threadCount);
        for (size_t i = 0; i < threadCount; ++i)
        {
            fWorkers.push_back(LLUtils::StartThread([this] { WorkerLoop(); }));
        }
    }

    ~PriorityTaskExecutor() { Stop(); }

    // Owner-thread shutdown: reject new submissions, cancel queued work, and join in-flight work.
    void Stop()
    {
        decltype(fQueue) cancelledItems;
        {
            std::lock_guard lock(fMutex);
            if (fStopping)
                return;
            fStopping = true;

            cancelledItems.swap(fQueue);
            fTaskLookup.clear();
        }

        // Canceled requests are no longer visible to workers; keep only their task states through notification.
        for (const auto& item : cancelledItems)
        {
            auto task = item.Result;
            task.SetError(TaskError::ExecutorStopped);
        }
        cancelledItems.clear();

        fCv.notify_all();

        for (auto& t : fWorkers)
            t.join();
    }

    TaskType Submit(Request request, int priority)
    {
        TaskType task = TaskType::CreatePending();

        {
            std::lock_guard lock(fMutex);
            if (fStopping)
            {
                task.SetError(TaskError::ExecutorStopped);
                return task;
            }

            auto it                        = fQueue.emplace(QueueItem{priority, fSequence++, std::move(request), task});
            fTaskLookup[task.fState.get()] = it;
        }

        fCv.notify_one();
        return task;
    }

    bool Reprioritize(const TaskType& task, int priority)
    {
        std::lock_guard lock(fMutex);
        const auto found = fTaskLookup.find(task.fState.get());
        if (found == fTaskLookup.end())
            return false;
        if (found->second->Priority == priority)
            return true;
        auto node             = fQueue.extract(found->second);
        node.value().Priority = priority;
        const auto updated    = fQueue.insert(std::move(node));
        found->second         = updated;
        // The task was already queued, so a worker is either processing or has been notified by Submit.
        return true;
    }

    bool Cancel(const TaskType& task)
    {
        {
            std::lock_guard lock(fMutex);
            const auto found = fTaskLookup.find(task.fState.get());
            if (found == fTaskLookup.end())
                return false;
            fQueue.erase(found->second);
            fTaskLookup.erase(found);
        }
        auto cancelledTask = task;
        cancelledTask.SetError(TaskError::Cancelled);
        return true;
    }

  private:

    struct QueueItem
    {
        int Priority;
        uint64_t Sequence;
        Request Req;
        TaskType Result;
    };

    struct Compare
    {
        bool operator()(const QueueItem& a, const QueueItem& b) const
        {
            if (a.Priority != b.Priority)
                return a.Priority > b.Priority;
            return a.Sequence < b.Sequence;
        }
    };

    void WorkerLoop()
    {
        while (true)
        {
            QueueItem item;

            {
                std::unique_lock lock(fMutex);
                fCv.wait(lock, [&] { return fStopping || !fQueue.empty(); });

                if (fStopping && fQueue.empty())
                    return;

                auto it = fQueue.begin();
                item    = std::move(*it);
                fTaskLookup.erase(item.Result.fState.get());
                fQueue.erase(it);
            }

            try
            {
                Response result = fProcess(item.Req);
                item.Result.SetValue(std::move(result));
            }
            catch (...)
            {
                item.Result.SetError(TaskError::ExecutorStopped);
            }
        }
    }

  private:

    std::multiset<QueueItem, Compare> fQueue;
    std::unordered_map<const typename TaskType::State*, decltype(fQueue.begin())> fTaskLookup;

    uint64_t fSequence = 0;

    std::vector<std::thread> fWorkers;
    ProcessFn fProcess;

    std::mutex fMutex;
    std::condition_variable fCv;
    bool fStopping = false;
};

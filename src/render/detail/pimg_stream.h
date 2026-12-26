#pragma once

#include "castlemist/extract/pimg.h"
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace castlemist::gfx::detail {
// No D3D/Win32 calls on workers. MFT rows and the path are copied; switching
// archive/layer or clearing the preview never races a reference into Gw2Dat.
class PimgStream {
public:
    struct Job {
        uint64_t generation=0;
        uint32_t id=0, target=0;
        MftData entry;
        std::shared_ptr<const std::string> path;
        bool square=false; // terrain array slices need identical dimensions
    };
    struct Result {
        uint64_t generation=0;
        uint32_t id=0,target=0;
        extract::PimgPixels pixels;
        std::string error;
    };
    PimgStream() {
        unsigned n=std::clamp(std::thread::hardware_concurrency(),1u,4u);
        try { for(unsigned i=0;i<n;++i) threads_.emplace_back([this]{run();}); }
        catch (...) { stop(); throw; }
    }
    ~PimgStream() { stop(); }
    PimgStream(const PimgStream&)=delete;
    PimgStream& operator=(const PimgStream&)=delete;
    void reset(uint64_t generation) {
        std::lock_guard lock(mutex_);
        generation_=generation; queue_.clear(); done_.clear();
    }
    // Replace, not append, the pending queue on pan/zoom. Already running
    // jobs can finish, but stale generations can never enter the new cache.
    bool schedule(uint64_t generation,const std::vector<Job>& wanted) {
        std::lock_guard lock(mutex_);
        if (generation!=generation_) return false;
        queue_.clear();
        std::set<uint32_t> seen;
        for (const auto& job:wanted) {
            if (queue_.size()+done_.size()>=48) break;
            if (active_.count({generation,job.id}) || !seen.insert(job.id).second) continue;
            bool finished=false;
            for (const auto& r:done_) if(r.id==job.id && r.generation==generation) { finished=true; break; }
            if (!finished) queue_.push_back(job);
        }
        cv_.notify_all();
        return !queue_.empty() || !done_.empty() ||
            std::any_of(active_.begin(),active_.end(),[&](const auto& a){return a.first==generation;});
    }
    std::deque<Result> take(size_t limit=SIZE_MAX) {
        std::lock_guard lock(mutex_);
        std::deque<Result> out;
        if (done_.size()<=limit) out.swap(done_);
        else while (out.size()<limit) {
            out.push_back(std::move(done_.front()));
            done_.pop_front();
        }
        return out;
    }
private:
    void stop() {
        { std::lock_guard lock(mutex_); stopping_=true; queue_.clear(); }
        cv_.notify_all();
        for(auto& t:threads_) if(t.joinable()) t.join();
    }
    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock,[&]{return stopping_ || !queue_.empty();});
                if(stopping_) return;
                job=std::move(queue_.front()); queue_.pop_front();
                active_.insert({job.generation,job.id});
            }
            Result r{job.generation,job.id,job.target,{}, {}};
            try {
                r.pixels=extract::decode_pimg_page(*job.path,job.entry,job.target);
                if (job.square) r.pixels=extract::resize_pimg_page(std::move(r.pixels),job.target,job.target);
            }
            catch(const std::exception& e) { r.error=e.what(); }
            catch(...) { r.error="unknown PIMG page decode failure"; }
            {
                std::lock_guard lock(mutex_);
                active_.erase({job.generation,job.id});
                if(!stopping_ && job.generation==generation_) done_.push_back(std::move(r));
            }
        }
    }
    std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::thread> threads_;
    std::deque<Job> queue_;
    std::deque<Result> done_;
    std::set<std::pair<uint64_t,uint32_t>> active_;
    uint64_t generation_=0;
    bool stopping_=false;
};
} // namespace castlemist::gfx::detail

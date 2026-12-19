#pragma once
#include "threading/ThreadPool.h"
#include <algorithm>
#include <exception>

// The owner holds immutable inputs until the join. Each ordinal owns its
// output slot. Neither exception unwinding nor scheduling can outlive it.
namespace ParallelRead {
template<class F>
void run(ThreadPool* workers,size_t count,size_t grain,const F& job) {
    const auto parts=workers && grain && count/grain>=2 && workers->idle()?
        std::min({size_t(8),workers->threadCount(),count/grain}):size_t(1);
    const auto range=[&](size_t part) {
        for(size_t i=count*part/parts;i<count*(part+1)/parts;++i)job(i);
    };
    if(parts<2){range(0);return;}
    std::vector<std::future<void>> jobs;
    jobs.reserve(parts-1);
    std::exception_ptr failure;
    try {
        for(size_t part=1;part<parts;++part)
            jobs.push_back(workers->enqueue([&,part]{range(part);}));
        range(0);
    } catch(...) {failure=std::current_exception();}
    for(auto& result:jobs) {
        try {result.get();}
        catch(...) {if(!failure)failure=std::current_exception();}
    }
    if(failure)std::rethrow_exception(failure);
}
}

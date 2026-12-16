// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace media {
// Single consumer, single transport owner. Never feed firmware from this worker.
// A seek outside the unread window invalidates in-flight results by generation.
inline constexpr size_t vod_read_ahead_bytes=128u*1024*1024;
inline constexpr size_t live_read_ahead_bytes=4u*1024*1024;
struct ReadAheadSnapshot { size_t buffered=0;uint64_t received=0; };
class ReadAhead {
public:
    using Reader=std::function<int(unsigned char*,int)>;
    using Seeker=std::function<bool(int64_t)>;
    using Failure=std::function<std::pair<std::string,bool>()>;
    explicit ReadAhead(size_t capacity):cap_(std::max<size_t>(1,capacity)){}
    ~ReadAhead(){stop();}
    ReadAhead(const ReadAhead&)=delete;
    ReadAhead& operator=(const ReadAhead&)=delete;
    bool stopping()const noexcept{return stop_.load();}
    bool interrupted()const noexcept{return stopping()||active_generation_.load()!=generation_.load();}
    void start(Reader read,Seeker seek,Failure failure,std::function<bool()> cancel){
        cancel_=std::move(cancel);seekable_=bool(seek);
        worker_=std::thread([this,read=std::move(read),seek=std::move(seek),failure=std::move(failure)]{
            try{produce(read,seek,failure);}catch(...){std::lock_guard lock(m_);worker_failed_=true;terminal_=-1;error_="Media read-ahead failed";recoverable_=false;cv_.notify_all();}
        });
    }
    void stop(){stop_=true;cv_.notify_all();if(worker_.joinable())worker_.join();}
    int read(unsigned char* dst,int size){
        if(!dst||size<=0)return -1;
        std::unique_lock lock(m_);
        while(!cancelled()&&queue_.empty()&&!terminal_)cv_.wait_for(lock,std::chrono::milliseconds(50));
        if(cancelled())return -1;
        if(queue_.empty())return terminal_>0?0:-1;
        size_t count=std::min(static_cast<size_t>(size),queue_.front().size()-front_);
        std::memcpy(dst,queue_.front().data()+front_,count);consume(count);cv_.notify_all();return static_cast<int>(count);
    }
    bool seek(int64_t position){
        std::lock_guard lock(m_);
        if(!seekable_||position<0||cancelled()||worker_failed_)return false;
        if(position>=position_&&static_cast<uint64_t>(position-position_)<=used_){consume(static_cast<size_t>(position-position_));cv_.notify_all();return true;}
        queue_.clear();front_=used_=0;position_=position;++generation_;terminal_=0;error_.clear();recoverable_=false;cv_.notify_all();return true;
    }
    int64_t tell()const{std::lock_guard lock(m_);return position_;}
    size_t buffered()const{std::lock_guard lock(m_);return used_;}
    ReadAheadSnapshot snapshot()const{std::lock_guard lock(m_);return {used_,received_};}
    std::pair<std::string,bool> failure()const{std::lock_guard lock(m_);return {error_,recoverable_};}
private:
    static constexpr size_t chunk=512u*1024,max_blocks=1024;
    const size_t cap_;
    std::atomic<bool> stop_{false};
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::thread worker_;
    std::function<bool()> cancel_;
    std::deque<std::vector<unsigned char>> queue_;
    size_t front_=0,used_=0;
    uint64_t received_=0; // accepted bytes, including new data after a seek
    int64_t position_=0;
    std::atomic<uint64_t> generation_{0},active_generation_{0};
    int terminal_=0; // 0 active, 1 EOF, -1 error
    std::string error_;
    bool recoverable_=false,seekable_=false,worker_failed_=false;
    bool cancelled()const noexcept{try{return stopping()||(cancel_&&cancel_());}catch(...){return true;}}
    void consume(size_t n){
        while(n){auto take=std::min(n,queue_.front().size()-front_);front_+=take;used_-=take;position_+=static_cast<int64_t>(take);n-=take;if(front_==queue_.front().size()){queue_.pop_front();front_=0;}}
    }
    void produce(const Reader& read,const Seeker& seek,const Failure& failure){
        std::vector<unsigned char> scratch(chunk);
        uint64_t applied=0;
        for(;;){
            std::unique_lock lock(m_);
            while(!cancelled()&&applied==generation_&&(terminal_||used_>=cap_||queue_.size()>=max_blocks))cv_.wait_for(lock,std::chrono::milliseconds(50));
            if(cancelled())break;
            const auto gen=generation_.load();
            active_generation_=gen;
            if(applied!=gen){const auto target=position_;lock.unlock();const bool ok=seek(target);lock.lock();applied=gen;if(gen!=generation_)continue;if(!ok){terminal_=-1;auto e=failure();error_=std::move(e.first);recoverable_=e.second;cv_.notify_all();continue;}}
            const auto count=std::min(chunk,cap_-used_);
            lock.unlock();int n=read(scratch.data(),static_cast<int>(count));lock.lock();
            if(cancelled())break;
            if(gen!=generation_)continue;
            if(n>0&&static_cast<size_t>(n)<=count){queue_.emplace_back(scratch.begin(),scratch.begin()+n);used_+=static_cast<size_t>(n);received_+=static_cast<uint64_t>(n);}
            else if(n==0)terminal_=1;
            else {terminal_=-1;auto e=failure();error_=std::move(e.first);recoverable_=e.second;}
            cv_.notify_all();
        }
        cv_.notify_all();
    }
};
}

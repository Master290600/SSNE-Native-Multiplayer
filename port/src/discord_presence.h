#pragma once

// Discord desktop IPC. Only the public application ID and the game session
// clock are used. No account login, friends list, invites or lobby metadata.
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include "../../launcher/src/launcher_json.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace port::discord {
enum class Status { unconfigured, inactive, waiting, active, rejected };
inline std::atomic<Status> status{Status::unconfigured};

inline bool valid_id(const std::string& id) {
    if (id.size()<17 || id.size()>20 || id.front()=='0') return false;
    uint64_t value=0;
    const auto end=id.data()+id.size();
    const auto result=std::from_chars(id.data(),end,value);
    return result.ec==std::errc{} && result.ptr==end;
}

// Public Discord application for Serious Sam Next Encounter.
inline constexpr char application_id[]="1581388439239262415";

#ifdef _WIN32
class Connection {
    HANDLE pipe_=INVALID_HANDLE_VALUE;
    std::string buffer_;
public:
    Connection()=default;
    Connection(const Connection&)=delete;
    ~Connection(){ if (pipe_!=INVALID_HANDLE_VALUE) CloseHandle(pipe_); }
    bool open(const std::wstring& name) {
        pipe_=CreateFileW(name.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
                          SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr);
        if (pipe_==INVALID_HANDLE_VALUE) return false;
        DWORD mode=PIPE_READMODE_BYTE|PIPE_NOWAIT;
        return SetNamedPipeHandleState(pipe_,&mode,nullptr,nullptr)!=FALSE;
    }
    bool send(uint32_t op,const std::string& json) {
        // RPC headers are two little-endian 32-bit words on Windows x64.
        const uint32_t header[]={op,uint32_t(json.size())};
        std::string frame(reinterpret_cast<const char*>(header),sizeof(header));
        frame+=json;
        DWORD n=0;
        return WriteFile(pipe_,frame.data(),DWORD(frame.size()),&n,nullptr) && n==frame.size();
    }
    // Drain bounded chunks and keep partial frames between polls.
    bool poll(bool& ready,bool& sent,bool& rejected) {
        char bytes[8192];
        DWORD n=0;
        if (!ReadFile(pipe_,bytes,sizeof(bytes),&n,nullptr)) return GetLastError()==ERROR_NO_DATA;
        if (!n) return false;
        buffer_.append(bytes,n);
        while(buffer_.size()>=8) {
            uint32_t h[2];
            std::memcpy(h,buffer_.data(),8);
            if (h[1]>65536) return false;
            if (buffer_.size()<8+h[1]) break;
            auto data=buffer_.substr(8,h[1]);
            buffer_.erase(0,8+h[1]);
            if (h[0]==3) { if(!send(4,data)) return false; continue; }
            if (h[0]==4) continue;
            if (h[0]!=1) return false;
            launcher::JSONValue obj;
            std::string error;
            if (!launcher::parse_json(data,obj,error) || !obj.object()) return false;
            auto field=[&](const char* key)->std::string_view {
                const auto* v=obj.find(key);
                return v && v->string() ? std::string_view(*v->string()) : std::string_view{};
            };
            if (field("evt")=="ERROR") { rejected=true; return false; }
            if (field("evt")=="READY") ready=true;
            if (field("cmd")=="SET_ACTIVITY" && field("nonce")=="ssne-start") sent=true;
        }
        return true;
    }
};

inline std::string activity(std::time_t start) {
    const std::string value=start
        ? "{\"type\":0,\"timestamps\":{\"start\":"+std::to_string(start)+"}}"
        : "null";
    return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":"+std::to_string(GetCurrentProcessId())+
           ",\"activity\":"+value+"},\"nonce\":\"ssne-"+(start?"start":"stop")+"\"}";
}

class Presence {
    using Clock=std::chrono::steady_clock;
    const std::string id_;
    const std::wstring prefix_;
    const std::time_t start_=std::time(nullptr);
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_=false;
    std::thread worker_;
    bool pause(int ms) {
        std::unique_lock lock(mutex_);
        return wake_.wait_for(lock,std::chrono::milliseconds(ms),[&]{return stop_;});
    }
    void run() {
        while (!pause(0)) {
            status=Status::waiting;
            bool rejected=false;
            for (int i=0;i<10;++i) {
                Connection c;
                if (!c.open(prefix_+std::to_wstring(i))) continue;
                if (!c.send(0,"{\"v\":1,\"client_id\":\""+id_+"\"}")) break;
                const auto deadline=Clock::now()+std::chrono::seconds(8);
                bool ready=false, published=false, acknowledged=false;
                while (acknowledged || Clock::now()<deadline) {
                    if (pause(acknowledged?300:50)) {
                        if (published) c.send(1,activity(0));
                        return;
                    }
                    if (!c.poll(ready,acknowledged,rejected)) break;
                    if (ready && !published) {
                        if (!c.send(1,activity(start_))) break;
                        published=true;
                    }
                    if (published && acknowledged) status=Status::active;
                }
                break;
            }
            status=rejected?Status::rejected:Status::waiting;
            if (pause(rejected?60000:10000)) return;
        }
    }
public:
    explicit Presence(std::string id,std::wstring prefix=LR"(\\?\pipe\discord-ipc-)")
        : id_(valid_id(id)?id:""),prefix_(std::move(prefix)) {
        status=id_.empty()?Status::unconfigured:Status::inactive;
    }
    ~Presence(){enable(false);}
    void enable(bool requested) {
        if (id_.empty() || requested==worker_.joinable()) return;
        if (requested) {
            stop_=false;
            worker_=std::thread([this]{run();});
        } else {
            { std::lock_guard lock(mutex_); stop_=true; }
            wake_.notify_one();
            worker_.join();
            status=Status::inactive;
        }
    }
};
#endif
} // namespace port::discord

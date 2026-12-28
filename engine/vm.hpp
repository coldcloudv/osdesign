#pragma once
#include <array>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace lab {
enum Policy { FIFO, LRU, CLOCK, ECLOCK, OPT };
inline const char* names[]={"FIFO","LRU","Clock","Clock+","OPT"};
struct Config {
    int bytes=16, frames=8, slots=32, quantum=2, latency=2;
    Policy policy=FIFO;
    int tlb=4;
    bool trap=false; // optionally demonstrate a runtime address exception
};
struct Op { char type; int address, value=0; };
struct Job { int size; std::vector<Op> ops; };
Job parse(const std::string& line);
struct Page { int slot, frame=-1; bool accessed=false, dirty=false; };
struct Frame { int pid=0, page=0, arrived=0, last=0; bool pinned=false; };
struct Stats {
    int accesses=0, faults=0, replacements=0, reads=0, writes=0, hits=0, switches=0;
};
struct Task {
    Job job;
    std::vector<Page> pages;
    int pc=0;
    bool retry=false;
};
struct Request { int pid, due; };
struct Translation { int pid,page,frame; };
struct Trace {
    int pid=0, address=0, page=0, offset=0, frame=-1, physical=-1, value=0;
    char op='-';
    std::string via;
};
class Machine {
    std::unique_ptr<FILE,decltype(&fclose)> disk{nullptr,fclose};
    std::vector<std::string> history;
    int nextPid=1, lastPid=0;
    void io(int slot,unsigned char* data,bool write);
    int victim();
    void finish(int pid);
    void invalidate(int frame);
    void event(std::string text);
public:
    Config cfg;
    int tick=0, current=0, left=0, hand=0;
    Stats total;
    Trace trace;
    std::map<int,Stats> stats;
    std::map<int,Task> tasks;
    std::deque<int> ready;
    std::deque<Request> pending;
    std::deque<Translation> cache;
    std::vector<Frame> frames;
    std::vector<unsigned char> ram;
    std::vector<bool> used;
    std::deque<std::string> log;
    std::vector<Job> jobs;
    explicit Machine(Config config={});
    int add(Job job);
    bool step();
    void run(int limit=1000000);
    std::vector<unsigned char> slotData(int slot);
    std::string state();
    void save(const std::wstring& path);
    static Machine load(const std::wstring& path);
};
}

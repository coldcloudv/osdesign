#include <fstream>
#include <stdexcept>
#include "vm.hpp"
#undef NDEBUG
#include <cassert>
#include <iostream>
using namespace lab;
int main(){
    for(auto policy:{FIFO,LRU,CLOCK,ECLOCK,OPT}){
        for(int f:{3,4}){
            Config c;c.frames=f;c.policy=policy;
            Machine a(c);
            a.add(parse("C 96 R 16 R 32 R 48 R 64 R 16 R 32 R 80 R 16 R 32 R 48 R 64 R 80"));
            a.run();
            std::cout<<names[policy]<<" "<<f<<" frames: "<<a.total.faults<<std::endl;
            if(policy==FIFO)assert(a.total.faults==(f==3?9:10));
            if(policy==LRU)assert(a.total.faults==(f==3?10:8));
            assert(a.total.writes==0 && a.total.accesses==12);
        }
    }
    for(auto policy:{FIFO,LRU,CLOCK,ECLOCK}){
        Config c;c.frames=1;c.policy=policy;
        Machine a(c);
        a.add(parse("C 17 W 0 11 R 16 R 0"));
        a.add(parse("C 17 W 0 22 R 16 R 0"));
        while(a.step()){
            assert(a.tick<100);
            if(a.trace.op=='R'&&a.trace.frame>=0&&!a.trace.address)
                assert(a.trace.value==11*a.trace.pid);
        }
        assert(a.total.accesses==6 && a.cache.empty());
    }
    Machine fast;fast.add(parse("C 16 W 0 13 R 0"));fast.run();
    assert(fast.total.hits==1 && fast.total.faults==1);

    Machine live;
    live.add(parse("C 32 W 1 87 R 1 R 18 R 1"));
    live.step();
    live.add(parse("C 32 W 1 99 R 1 R 25"));
    do{
        live.save(L"test.pvm");
        Machine copy=Machine::load(L"test.pvm");
        assert(copy.state()==live.state());
        if(!live.step())break;
        copy.step();
        assert(copy.state()==live.state()&&copy.log==live.log);
    }while(true);
    std::ofstream("test.pvm",std::ios::app)<<"bad";
    bool rejected=false;
    try{Machine::load(L"test.pvm");}catch(const std::exception&){rejected=true;}
    assert(rejected);
    std::remove("test.pvm");
    for(auto policy:{FIFO,LRU,CLOCK,ECLOCK,OPT}){
        Config c;c.policy=policy;c.frames=2;c.slots=3;c.bytes=32;c.latency=3;
        Machine small(c);
        small.add(parse("C 65 W 0 11 R 32 R 64 R 0"));
        auto before=small.state();
        for(auto script:{"C 1 R 0","C 4 R 4","C 3 W 0 256","C 0 R 0","C 3"}){
            bool invalid=false;
            try{small.add(parse(script));}catch(const std::exception&){invalid=true;}
            assert(invalid&&small.state()==before);
        }
        small.run();assert(small.trace.value==11);
        small.add(parse("C 1 R 0"));small.run();assert(small.trace.value==0);
    }
    Config trap;trap.trap=true;
    Machine guarded(trap);
    guarded.add(parse("C 17 W 16 13 R 17"));
    guarded.run();assert(guarded.trace.physical==-1 && guarded.total.accesses==1);
    Machine m;
    m.add(parse("C 144 W 5 77 R 16 R 32 R 48 R 64 R 80 R 96 R 112 R 128 R 5"));
    m.step();assert(m.pending.size()==1&&m.tasks.at(1).pc==0);
    m.run();assert(m.trace.value==77&&m.trace.physical==21&&m.total.writes==1&&m.total.replacements==2);
    for(bool b:m.used)assert(!b);
    std::cout<<"PASS paging, writeback, reclaim\n";
}

#include "vm.hpp"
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

    Machine m;
    m.add(parse("C 144 W 5 77 R 16 R 32 R 48 R 64 R 80 R 96 R 112 R 128 R 5"));
    m.step();assert(m.pending.size()==1&&m.tasks.at(1).pc==0);
    m.run();assert(m.trace.value==77&&m.trace.physical==21&&m.total.writes==1&&m.total.replacements==2);
    for(bool b:m.used)assert(!b);
    std::cout<<"PASS paging, writeback, reclaim\n";
}

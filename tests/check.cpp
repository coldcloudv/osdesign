#include "vm.hpp"
#include <cassert>
#include <iostream>
using namespace lab;
int main(){
    Machine m;
    m.add(parse("C 144 W 5 77 R 16 R 32 R 48 R 64 R 80 R 96 R 112 R 128 R 5"));
    m.step();assert(m.pending.size()==1&&m.tasks.at(1).pc==0);
    m.run();assert(m.trace.value==77&&m.trace.physical==21&&m.total.writes==1&&m.total.replacements==2);
    for(bool b:m.used)assert(!b);
    std::cout<<"PASS paging, writeback, reclaim\n";
}

#include "vm.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace lab {
using namespace std;
// A portable event journal plus a canonical image. Re-execution reconstructs
// queues and pointers, then every persisted field is checked before adoption.
string Machine::state(){
    ostringstream o;
    o<<"PVM2 "<<cfg.bytes<<' '<<cfg.frames<<' '<<cfg.slots<<' '<<cfg.quantum<<' '
     <<cfg.latency<<' '<<int(cfg.policy)<<' '<<cfg.tlb<<' '<<cfg.trap<<'\n';
    size_t i=0;
    for(auto& h:history){
        if(h=="S"){o<<"S\n";continue;}
        auto& j=jobs.at(i++);
        o<<"C "<<j.size;
        for(auto op:j.ops){
            o<<' '<<op.type<<' '<<op.address;
            if(op.type=='W')o<<' '<<op.value;
        }
        o<<'\n';
    }
    o<<"END\nCPU "<<tick<<' '<<current<<' '<<left<<' '<<nextPid<<' '<<lastPid<<' '<<hand<<'\n';
    for(auto& [id,t]:tasks){
        o<<"PCB "<<id<<' '<<t.pc<<' '<<t.retry<<'\n';
        for(auto p:t.pages)o<<"PTE "<<p.slot<<' '<<p.frame<<' '<<p.accessed<<' '<<p.dirty<<'\n';
    }
    for(int id:ready)o<<"READY "<<id<<'\n';
    for(auto r:pending)o<<"IO "<<r.pid<<' '<<r.due<<'\n';
    for(auto f:frames)o<<"FRAME "<<f.pid<<' '<<f.page<<' '<<f.arrived<<' '<<f.last<<' '<<f.pinned<<'\n';
    for(auto e:cache)o<<"TLB "<<e.pid<<' '<<e.page<<' '<<e.frame<<'\n';
    for(auto [id,s]:stats)o<<"STAT "<<id<<' '<<s.accesses<<' '<<s.faults<<' '<<s.replacements
        <<' '<<s.reads<<' '<<s.writes<<' '<<s.hits<<' '<<s.switches<<'\n';
    o<<"RAM";
    for(auto b:ram)o<<' '<<int(b);
    o<<"\nSWAP";
    array<unsigned char,128> data{};
    for(int j=0;j<cfg.slots;j++){
        io(j,data.data(),false);
        for(int k=0;k<cfg.bytes;k++)o<<' '<<int(data[k]);
    }
    return o.str()+"\n";
}
void Machine::save(const wstring& path){
    auto data=state();
    if(data.size()>32*1024*1024||history.size()>1000000)throw runtime_error("Snapshot too large");
    auto temp=path+L".tmp";
    ofstream out(filesystem::path(temp),ios::binary);
    out<<data;out.close();
    if(!out||!MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw runtime_error("Cannot save snapshot");
}
Machine Machine::load(const wstring& path){
    if(filesystem::file_size(filesystem::path(path))>32*1024*1024)throw runtime_error("Snapshot too large");
    ifstream in(filesystem::path(path),ios::binary);
    string original((istreambuf_iterator<char>(in)),{});
    istringstream input(original);
    string line,tag;Config c;int policy;
    if(!(input>>tag>>c.bytes>>c.frames>>c.slots>>c.quantum>>c.latency>>policy>>c.tlb>>c.trap)
        ||tag!="PVM2"||policy<0||policy>OPT)throw runtime_error("Expected PVM2 snapshot");
    c.policy=Policy(policy);
    Machine temp(c);
    getline(input,line);
    while(getline(input,line)&&line!="END"){
        if(temp.history.size()>=1000000)throw runtime_error("History too long");
        if(line=="S"){
            if(!temp.step())throw runtime_error("Invalid idle step");
        }else temp.add(parse(line));
    }
    if(line!="END"||temp.state()!=original)throw runtime_error("Snapshot consistency check failed");
    return temp;
}
}


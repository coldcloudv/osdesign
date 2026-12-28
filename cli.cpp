#include "vm.hpp"
#include <iostream>
#include <iomanip>
#include <sstream>
#include <filesystem>
using namespace lab;
using namespace std;

static void show(const Machine& m){
    auto a=m.total;
    cout<<"T="<<m.tick<<" CPU="<<m.current<<" left="<<m.left<<" ready:";
    for(int id:m.ready)cout<<" P"<<id;
    cout<<" waiting:";
    for(auto r:m.pending)cout<<" P"<<r.pid<<"@"<<r.due;
    cout<<"\nFrames: ";
    for(auto f:m.frames)cout<<(f.pid?'1':'0');
    cout<<" Swap: ";
    for(bool b:m.used)cout<<b;
    cout<<"\nPID VPN FRAME SLOT A D\n";
    for(auto& [id,t]:m.tasks){
        int vpn=0;
        for(auto p:t.pages)
            cout<<id<<"   "<<vpn++<<"   "<<p.frame<<"    "<<p.slot<<"    "<<p.accessed<<" "<<p.dirty<<"\n";
    }
    cout<<"access="<<a.accesses<<" faults="<<a.faults<<" rate="<<fixed<<setprecision(2)
        <<(a.accesses?100.*a.faults/a.accesses:0)<<"% replacements="<<a.replacements
        <<" reads="<<a.reads<<" writes="<<a.writes<<" TLB_hits="<<a.hits
        <<" switches="<<a.switches<<"\n";
}
static void advanceOne(Machine& m){
    if(!m.step()){cout<<"idle\n";return;}
    auto prefix="T"+to_string(m.tick)+"  ";
    for(auto& s:m.log)if(s.find(prefix)==0)cout<<s<<"\n";
    auto t=m.trace;
    if(m.log.back().find("CPU ")!=string::npos)return;
    cout<<"P"<<t.pid<<" VA "<<t.address<<" -> page "<<t.page<<" offset "<<t.offset<<" / "<<t.via;
    if(t.frame>=0)cout<<" -> frame "<<t.frame<<" * "<<m.cfg.bytes<<" + "<<t.offset<<" = PA "<<t.physical<<" value "<<t.value;
    cout<<"\n";
}
int main(){
    Machine m;
    cout<<"C bytes R addr W addr value | S [ticks] | RUN | P | SAVE path | LOAD path | E\n"
        <<"NEW FIFO/LRU/Clock/Clock+/OPT bytes frames slots quantum latency tlb trap(0/1)\n";
    string line,cmd;
    while(getline(cin,line)){
        istringstream in(line);
        if(!(in>>cmd))continue;
        try{
            if(cmd=="E")break;
            if(cmd=="C"){cout<<"Created P"<<m.add(parse(line))<<"\n";}
            else if(cmd=="P")show(m);
            else if(cmd=="S"||cmd=="RUN"){
                int n=cmd=="RUN"?1000000:1;
                if(cmd=="S" && (in>>ws).peek()!=EOF && (!(in>>n)||n<1||n>1000000))
                    throw invalid_argument("S 1..1000000");
                while(n-- && !m.tasks.empty())advanceOne(m);
                show(m);
            }else if(cmd=="SAVE"||cmd=="LOAD"){
                string file;getline(in>>ws,file);
                if(file.empty())throw invalid_argument("Snapshot path required");
                auto path=filesystem::u8path(file).wstring();
                if(cmd=="SAVE"){m.save(path);cout<<"Saved T="<<m.tick<<"\n";}
                else {m=Machine::load(path);show(m);}
            }else if(cmd=="NEW"){
                string alg;Config c;
                if(!(in>>alg>>c.bytes>>c.frames>>c.slots>>c.quantum>>c.latency>>c.tlb>>c.trap))
                    throw invalid_argument("Missing configuration");
                int k=0;while(k<5&&alg!=names[k])++k;
                if(k==5)throw invalid_argument("Unknown algorithm");
                c.policy=Policy(k);m=Machine(c);show(m);
            }else cout<<"Unknown command\n";
        }catch(const exception& e){cout<<"Error: "<<e.what()<<"\n";}
    }
}

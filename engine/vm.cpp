#include "vm.hpp"
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <limits>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <share.h>
namespace lab {
using namespace std;
Job parse(const string& line){
    istringstream in(line);
    string type;
    Job j{};
    if(!(in>>type) || type!="C" || !(in>>j.size)) throw invalid_argument("C bytes R addr W addr value");
    while(in>>type){
        Op op{};
        if((type!="R" && type!="W") || !(in>>op.address) ||
            (type=="W" && !(in>>op.value))) throw invalid_argument("Invalid R/W operation");
        op.type=type[0];
        j.ops.push_back(op);
    }
    return j;
}
Machine::Machine(Config c): cfg(c){
    if(c.bytes<16||c.bytes>128||(c.bytes&(c.bytes-1))||c.frames<1||c.frames>16||
       c.slots<1||c.slots>128||c.latency<1||c.latency>10||c.quantum<1||c.quantum>100||
       c.tlb<0||c.tlb>16||c.policy<FIFO||c.policy>OPT) throw invalid_argument("Invalid configuration");
    frames.resize(c.frames);
    ram.resize(c.bytes*c.frames);
    used.resize(c.slots);
    // Windows tmpfile() may target a non-writable drive root.
    wchar_t dir[MAX_PATH+1]{},name[MAX_PATH+1]{};
    DWORD len=GetTempPathW(MAX_PATH,dir);
    if(!len||len>=MAX_PATH||!GetTempFileNameW(dir,L"pvm",0,name))
        throw runtime_error("Cannot allocate temporary swap file");
    disk.reset(_wfsopen(name,L"w+bTD",_SH_DENYRW));
    if(!disk){DeleteFileW(name);throw runtime_error("Cannot open temporary swap file");}
    vector<unsigned char> zero(c.bytes*c.slots);
    if(!disk||fwrite(zero.data(),1,zero.size(),disk.get())!=zero.size()||fflush(disk.get()))
        throw runtime_error("Cannot create swap file");
}
void Machine::io(int slot,unsigned char* data,bool write){
    FILE* f=disk.get();
    clearerr(f);
    if(fseek(f,slot*cfg.bytes,SEEK_SET) ||
       (write ? fwrite(data,cfg.bytes,1,f) : fread(data,cfg.bytes,1,f))!=1 ||
       (write && fflush(f))) throw runtime_error("Swap I/O failed");
}
vector<unsigned char> Machine::slotData(int slot){
    if(slot<0||slot>=cfg.slots||!used[slot])throw invalid_argument("Unused swap slot");
    vector<unsigned char> bytes(cfg.bytes);
    io(slot,bytes.data(),false);
    return bytes;
}
void Machine::event(string s){
    log.push_back("T"+to_string(tick)+"  "+s);
    if(log.size()>100) log.pop_front();
}
int Machine::add(Job j){
    if(cfg.policy==OPT && !tasks.empty())throw invalid_argument("OPT: single process only");
    if(j.size<1||j.size>cfg.bytes*cfg.slots||j.ops.empty()||j.ops.size()>10000)
        throw invalid_argument("Invalid size or script length");
    for(auto op:j.ops)
        if((op.type!='R'&&op.type!='W')||op.address<0||(!cfg.trap && op.address>=j.size)||op.value<0||op.value>255)
            throw invalid_argument("Address or byte out of range");
    int count=(j.size+cfg.bytes-1)/cfg.bytes;
    Task task{j,{}};
    for(int s=0;s<cfg.slots&&count;s++) if(!used[s]){
        task.pages.push_back({s}); --count;
    }
    if(count) throw runtime_error("Swap full");
    // Stage the reservation. No occupied slot is touched on a failed write.
    vector<unsigned char> zero(task.pages.size()*cfg.bytes);
    // Write each contiguous group once; publish slot ownership only after flush.
    for(size_t a=0,b;a<task.pages.size();a=b){
        b=a+1;
        while(b<task.pages.size() && task.pages[b].slot==task.pages[b-1].slot+1)++b;
        if(fseek(disk.get(),task.pages[a].slot*cfg.bytes,SEEK_SET)||
           fwrite(zero.data(),cfg.bytes,b-a,disk.get())!=b-a)
            throw runtime_error("Swap initialization failed");
    }
    if(fflush(disk.get()))throw runtime_error("Swap flush failed");
    for(auto p:task.pages) used[p.slot]=true;
    int id=nextPid++;
    tasks.emplace(id,move(task)); stats[id]={}; ready.push_back(id);
    jobs.push_back(j); history.push_back("C");
    event("P"+to_string(id)+" 创建 · "+to_string(tasks.at(id).pages.size())+" 页");
    return id;
}
void Machine::invalidate(int f){
    cache.erase(remove_if(cache.begin(),cache.end(),[f](auto x){return x.frame==f;}),cache.end());
}
void Machine::finish(int id){
    for(auto p:tasks.at(id).pages){
        used[p.slot]=false;
        if(p.frame<0) continue;
        invalidate(p.frame);
        frames[p.frame]={};
        fill_n(ram.begin()+p.frame*cfg.bytes,cfg.bytes,0);
    }
    tasks.erase(id); current=left=0;
    event("P"+to_string(id)+" 结束 · 页框及交换槽已回收");
}
int Machine::victim(){
    int best=-1,score=-1;
    for(int i=0;i<cfg.frames;i++){
        auto f=frames[i];
        if(!f.pid)return i;
        if(f.pinned)continue;
        int priority=tick-(cfg.policy==LRU ? f.last : f.arrived);
        if(cfg.policy==OPT){
            // Single-process offline baseline: farthest next reference.
            const auto& t=tasks.at(f.pid);
            int end=(int)t.job.ops.size(), k=t.pc+1;
            while(k<end && t.job.ops[k].address/cfg.bytes!=f.page)++k;
            priority=k;
        }
        if(best<0||priority>score){best=i;score=priority;}
    }
    if(best<0 || (cfg.policy!=CLOCK && cfg.policy!=ECLOCK))return best;
    // Clock+ first looks for clean unreferenced pages without clearing A.
    for(int pass=0;;pass++){
        bool clean=cfg.policy==ECLOCK && pass%2==0;
        for(int j=0;j<cfg.frames;j++){
            int i=hand;hand=(hand+1)%cfg.frames;
            auto f=frames[i];
            if(f.pinned)continue;
            auto& p=tasks.at(f.pid).pages[f.page];
            if(!p.accessed && (!clean||!p.dirty))return i;
            if(!clean)p.accessed=false;
        }
    }
}
// One clock edge: at most one disk completion and one CPU reference.
// A newly loaded frame stays pinned until the blocked instruction retries.
bool Machine::step(){
    if(tasks.empty())return false;
    int now=tick+1;
    if(!pending.empty() && pending.front().due<=now){
        int id=pending.front().pid;
        auto& t=tasks.at(id);
        int vpn=t.job.ops[t.pc].address/cfg.bytes;
        auto& p=t.pages[vpn];
        array<unsigned char,128> data{};
        // Clock may clear A bits during its scan. Roll them back if disk I/O fails.
        int savedHand=hand;
        array<bool,16> accessed{};
        for(int j=0;j<cfg.frames;j++){
            auto f=frames[j];
            if(f.pid)accessed[j]=tasks.at(f.pid).pages[f.page].accessed;
        }
        int f=victim();
        if(f>=0){
            auto old=frames[f];
            auto ptr=ram.data()+f*cfg.bytes;
            try{
                io(p.slot,data.data(),false);
                if(old.pid){
                    auto& prev=tasks.at(old.pid).pages[old.page];
                    if(prev.dirty)io(prev.slot,ptr,true);
                }
            }catch(...){
                hand=savedHand;
                for(int j=0;j<cfg.frames;j++){
                    auto fr=frames[j];
                    if(fr.pid)tasks.at(fr.pid).pages[fr.page].accessed=accessed[j];
                }
                throw;
            }
            string msg;
            if(old.pid){
                auto& prev=tasks.at(old.pid).pages[old.page];
                if(prev.dirty){

                    total.writes++; stats[old.pid].writes++;
                }
                msg=" · 淘汰 P"+to_string(old.pid)+"/"+to_string(old.page)+(prev.dirty?" 写回":" 干净");
                prev={prev.slot}; invalidate(f);
                total.replacements++; stats[id].replacements++;
            }
            copy_n(data.begin(),cfg.bytes,ptr);
            p.frame=f; frames[f]={id,vpn,now,now,true};
            total.reads++; stats[id].reads++;
            pending.pop_front(); ready.push_back(id);
            tick=now;
            event("P"+to_string(id)+" 页"+to_string(vpn)+" 调入 F"+to_string(f)+msg);
        }
    }
    tick=now; history.push_back("S");
    if(!current){
        if(ready.empty()){event("CPU 等待磁盘");return true;}
        current=ready.front();ready.pop_front(); left=cfg.quantum;
        if(lastPid && lastPid!=current){total.switches++;stats[current].switches++;}
        lastPid=current;
    }
    int id=current;
    Task& t=tasks.at(id);
    auto& st=stats[id];
    auto op=t.job.ops[t.pc];
    int v=op.address/cfg.bytes, off=op.address%cfg.bytes;
    if(op.address>=t.job.size){
        trace={id,op.address,v,off,-1,-1,op.value,op.type,"越界 · 终止进程"};
        event("P"+to_string(id)+" 地址越界 "+to_string(op.address)+" ≥ "+to_string(t.job.size));
        finish(id);
        return true;
    }
    auto& p=t.pages[v];
    trace={id,op.address,v,off,-1,-1,op.value,op.type,"页表"};
    if(!t.retry){total.accesses++;st.accesses++;}
    auto hit=find_if(cache.begin(),cache.end(),[=](auto x){return x.pid==id && x.page==v;});
    if(p.frame<0){
        t.retry=true; total.faults++;st.faults++;
        pending.push_back({id,tick+cfg.latency});
        current=left=0; trace.via="缺页 · 阻塞";
        event("P"+to_string(id)+" 缺页 "+to_string(v)+" · 等待至 T"+to_string(tick+cfg.latency));
        return true;
    }
    int f=hit==cache.end()?p.frame:hit->frame;
    trace.via=t.retry?"调入后重试":"页表";
    if(hit!=cache.end()){
        ++st.hits;++total.hits;trace.via="TLB 命中";cache.erase(hit);
    }
    if(cfg.tlb){
        cache.push_front({id,v,f});
        if((int)cache.size()>cfg.tlb)cache.pop_back();
    }
    t.retry=false;
    frames[f].pinned=false;frames[f].last=tick;p.accessed=true;
    trace.frame=f;trace.physical=f*cfg.bytes+off;
    auto& cell=ram[trace.physical];
    if(op.type=='W'){cell=(unsigned char)op.value;p.dirty=true;}
    trace.value=cell;
    event("P"+to_string(id)+" "+op.type+" "+to_string(op.address)+" → "+to_string(trace.physical)+" = "+to_string(cell));
    ++t.pc;--left;
    if(t.pc==(int)t.job.ops.size())finish(id);
    else if(left==0){ready.push_back(id);current=0;}
    return true;
}
void Machine::run(int limit){
    while(!tasks.empty() && limit-->0)step();
    if(!tasks.empty())throw runtime_error("Step limit exceeded");
}
}

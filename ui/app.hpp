// Shared application state for the single native window.
constexpr int W=1200,H=820;
int width=W,height=H,tab=0,scroll=0,selected=0,interval=500;
HWND win,edit;
Machine vm;
Config draft;
bool running=false;
string note="输入 C 字节数 R 地址 或 W 地址 值，按回车创建。也可直接加载算例。";
struct Button{RECT box;function<void()> fn;};
vector<Button> buttons;
struct Row{string name; Stats s; int ticks;};
vector<Row> rows;
string comparison;
void refresh(){InvalidateRect(win,nullptr,FALSE);}
void pauseRun(){KillTimer(win,1);running=false;}
void invokeAction(function<void()> fn){
    try{fn();}
    catch(const exception& e){pauseRun();note=string("操作未完成  /  ")+e.what();}
    refresh();
}
void stepOnce(){
    if(!vm.step()||vm.tasks.empty()){pauseRun();note="执行结束  /  可查看各进程统计，或在算法对照中重放。";}
    else note=vm.log.back();
}
void toggle(){
    if(running){pauseRun();note="已暂停";return;}
    if(vm.tasks.empty()){note="请先创建进程或加载算例";return;}
    running=true;SetTimer(win,1,interval,nullptr);
}
void changed(){
    pauseRun();tab=scroll=selected=0;draft=vm.cfg;rows.clear();comparison.clear();
}
bool replaceOK(){
    pauseRun();
    return vm.tasks.empty()||MessageBoxW(win,L"当前还有进程，替换现场前请确认已经保存。继续吗？",
        L"替换现场",MB_OKCANCEL|MB_DEFBUTTON2)==IDOK;
}
void submit(){
    vector<char> text(GetWindowTextLengthA(edit)+1);
    GetWindowTextA(edit,text.data(),(int)text.size());
    auto job=parse(text.data());int id=vm.add(job);
    changed();selected=id;note=vm.log.back();
}
const string classic="C 96 R 16 R 32 R 48 R 64 R 16 R 32 R 80 R 16 R 32 R 48 R 64 R 80";
void example(int i){
    if(!replaceOK())return;
    Config c;
    if(i==2)c.frames=3;
    Machine m(c);
    if(i==0)m.add(parse("C 144 W 5 77 R 16 R 32 R 48 R 64 R 80 R 96 R 112 R 128 R 5"));
    if(i==1){
        m.add(parse("C 32 W 0 12 R 0 R 16 R 0"));
        m.add(parse("C 32 W 0 99 R 0 R 16 R 0"));
    }
    if(i==2)m.add(parse(classic));
    vm=move(m);changed();note="已载入算例及其默认参数。按 F6 单步，F5 自动运行或暂停。";
}
wstring choose(bool save,bool csv=false){
    wchar_t file[4096]{};
    OPENFILENAMEW of{};of.lStructSize=sizeof of;of.hwndOwner=win;
    of.lpstrFile=file;of.nMaxFile=4096;
    of.lpstrFilter=csv?L"CSV\0*.csv\0\0":L"Paging snapshot\0*.pvm\0\0";
    of.lpstrDefExt=csv?L"csv":L"pvm";
    of.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    return (save?GetSaveFileNameW(&of):GetOpenFileNameW(&of))?file:L"";
}
void snapshot(bool save){
    pauseRun();
    if(!save&&!replaceOK())return;
    auto path=choose(save);
    if(path.empty())return;
    if(save)vm.save(path);
    else{vm=Machine::load(path);changed();}
    note=string(save?"快照已保存":"现场已恢复")+"  /  T"+to_string(vm.tick);
}
string percent(int a,int b){
    if(!b)return "—";
    ostringstream o;o<<fixed<<setprecision(2)<<100.0*a/b<<"%";return o.str();
}
void compare(bool anomaly){
    pauseRun();vector<Row> r;
    if(!anomaly&&vm.jobs.empty())throw runtime_error("Create a job first");
    for(int i=0;i<5;i++){
        if(!anomaly&&i==OPT&&vm.jobs.size()!=1)continue;
        for(int j=0;j<(anomaly?2:1);j++){
            Config c=anomaly?Config{}:vm.cfg;
            if(anomaly)c.frames=3+j;
            c.policy=Policy(i);
            Machine m(c);
            if(anomaly)m.add(parse(classic));
            else for(auto& job:vm.jobs)m.add(job);
            m.run();
            r.push_back({string(names[i])+" / "+to_string(c.frames),m.total,m.tick});
        }
    }
    rows=move(r);
    comparison=anomaly?"经典序列  1 2 3 4 1 2 5 1 2 3 4 5    /    3 帧与 4 帧":"全部已提交脚本从 T0 同时开始，采用相同配置。OPT 仅用于单进程。";
    note="对照在独立实例中完成，当前现场未改变";
}
void exportData(){
    pauseRun();auto path=choose(true,true);if(path.empty())return;
    ofstream out{std::filesystem::path(path)};
    out<<"scope,accesses,hits,faults,rate,evictions,reads,writes,tlb_hits,switches\n";
    auto put=[&](string label,Stats s){
        out<<label<<','<<s.accesses<<','<<s.accesses-s.faults<<','<<s.faults<<','
           <<percent(s.faults,s.accesses)<<','<<s.replacements<<','<<s.reads<<','
           <<s.writes<<','<<s.hits<<','<<s.switches<<'\n';
    };
    put("system",vm.total);
    for(auto& [id,s]:vm.stats)put("P"+to_string(id),s);
    for(auto& row:rows)put(row.name,row.s);
    out.close();if(!out)throw runtime_error("CSV write failed");
    note="统计已导出";
}

void inspectBytes(int id,int vpn){
    pauseRun();
    auto it=vm.tasks.find(id);
    if(it==vm.tasks.end()||vpn>=(int)it->second.pages.size())return;
    auto page=it->second.pages.at(vpn);
    auto data=vm.slotData(page.slot);
    wostringstream o;
    o<<L"P"<<id<<L"    虚拟页 "<<vpn<<L"    "<<(page.dirty?L"已修改":L"干净")<<L"\n";
    auto dump=[&](const unsigned char* bytes){
        for(int n=0;n<vm.cfg.bytes;n++){
            if(n%16==0)o<<L"\n";
            o<<hex<<setw(2)<<setfill(L'0')<<int(bytes[n])<<L" ";
        }
        o<<dec<<L"\n";
    };
    if(page.frame>=0){
        o<<L"\n物理页框 F"<<page.frame;
        dump(vm.ram.data()+page.frame*vm.cfg.bytes);
    }else o<<L"\n尚未驻留\n";
    o<<L"\n交换槽 "<<page.slot;
    dump(data.data());
    o<<L"\n每行 16 字节，十六进制。脏页以物理页框为准。";
    MessageBoxW(win,o.str().c_str(),L"页内容对照",MB_OK);
}

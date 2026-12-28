// Fixed logical canvas, scaled as the window resizes. All colors are black or white.
HDC dc;
int zoom(int x){return x*width/W;}
int sy(int y){return y*height/H;}
void box(int x,int y,int w,int h,bool black=false){
    RECT r{zoom(x),sy(y),zoom(x+w),sy(y+h)};
    auto ink=(HBRUSH)GetStockObject(BLACK_BRUSH);
    if(black)FillRect(dc,&r,ink);else FrameRect(dc,&r,ink);
}
void txt(int x,int y,int w,string s,int size=16,bool bold=false,bool white=false,bool center=false,int h=30){
    int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);
    wstring text(n,0);MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,text.data(),n);
    auto font=CreateFontW(-min(zoom(size),sy(size)),0,0,0,bold?700:400,0,0,0,DEFAULT_CHARSET,
        0,0,ANTIALIASED_QUALITY,0,L"Microsoft YaHei UI");
    auto old=SelectObject(dc,font);
    SetTextColor(dc,white?RGB(255,255,255):0);
    RECT r{zoom(x),sy(y),zoom(x+w),sy(y+h)};
    DrawTextW(dc,text.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|(center?DT_CENTER:0));
    SelectObject(dc,old);DeleteObject(font);
}
void btn(int x,int y,int w,string s,function<void()> fn,bool on=false,int h=34){
    box(x,y,w,h,on);txt(x+2,y,w-4,s,15,on,on,true,h);
    buttons.push_back({{x,y,x+w,y+h},fn});
}
string pid(int i){return i?"P"+to_string(i):"—";}
string desc(int id){
    if(vm.current==id)return "运行";
    for(auto r:vm.pending)if(r.pid==id)return "等待 T"+to_string(r.due);
    return vm.tasks.count(id)?"就绪":"结束";
}
void metrics(){
    auto a=vm.total;
    vector<pair<string,string>> data={
        {"访存",to_string(a.accesses)},{"命中",to_string(a.accesses-a.faults)},
        {"缺页",to_string(a.faults)},{"缺页率",percent(a.faults,a.accesses)},
        {"置换",to_string(a.replacements)},{"读盘",to_string(a.reads)},
        {"写回",to_string(a.writes)},{"TLB 命中率",percent(a.hits,a.accesses)},
        {"进程切换",to_string(a.switches)}};
    for(int j=0;j<(int)data.size();j++){
        int x=22+129*j;
        txt(x,179,125,data[j].first,14);
        txt(x,205,126,data[j].second,23,true);
    }
    box(20,246,1160,2,true);
}
void overview(){
    auto t=vm.trace;auto c=vm.cfg;
    txt(22,256,700,"01    地址转换     /     "+string(names[c.policy])+"     ·     每页 "+to_string(c.bytes)+" B",19,true);
    string path=t.pid?pid(t.pid)+"   "+t.op+"  "+to_string(t.address)+"    →    页 "+to_string(t.page)
        +"  +  偏移 "+to_string(t.offset)+"    →    "+t.via:"等待访存指令";
    if(t.frame>=0)path+="    →    F"+to_string(t.frame)+" × "+to_string(c.bytes)+" + "+to_string(t.offset)
        +" = "+to_string(t.physical)+"    →    值 "+to_string(t.value);
    txt(22,293,1156,path,21,true);
    txt(22,341,650,"02    物理内存     /     黑色为最近访问的页框，* 表示脏页",17,true);
    int used=0;
    for(int j=0;j<c.frames;j++){
        auto f=vm.frames[j];int x=22+j%8*93,y=383+j/8*55;
        bool mark=f.pid&&t.frame==j;
        string label="空闲";
        if(f.pid){
            used++;label=pid(f.pid)+":"+to_string(f.page);
            if(vm.tasks.at(f.pid).pages[f.page].dirty)label+="*";
        }
        box(x,y,88,50,mark);
        txt(x,y,88,"F"+to_string(j)+(f.pinned?" 锁定":""),13,false,mark,true,22);
        txt(x,y+21,88,label,15,true,mark,true,26);
    }
    int slots=count(vm.used.begin(),vm.used.end(),true);
    txt(22,502,740,"03    交换区    "+to_string(slots)+" / "+to_string(c.slots)+"    ·    黑色已占用        内存利用率 "+percent(used,c.frames),17,true);
    for(int j=0;j<c.slots;j++)box(22+j%32*23,541+j/32*19,20,16,vm.used[j]);
    txt(790,341,380,"04    CPU  "+pid(vm.current)+"     剩余配额 "+to_string(vm.left),17,true);
    string q="就绪  ";for(int i:vm.ready)q+=pid(i)+"  ";
    txt(790,380,385,q);
    q="阻塞  ";for(auto r:vm.pending)q+=pid(r.pid)+"@"+to_string(r.due)+"  ";
    txt(790,412,385,q);
    txt(790,457,380,"TLB    /    进程 : 页号 → 页框",16,true);
    for(int i=0;i<(int)vm.cache.size();i++){
        auto e=vm.cache[i];txt(790+i%4*99,495+i/4*30,98,pid(e.pid)+":"+to_string(e.page)+"→"+to_string(e.frame),13);
    }
    box(20,627,1160,1,true);
    txt(22,639,1140,"05    事件记录    /    滚轮查看历史",16,true);
    scroll=min(scroll,max(0,(int)vm.log.size()-4));
    int end=(int)vm.log.size()-scroll;
    for(int i=max(0,end-4),y=672;i<end;i++,y+=25)txt(22,y,1150,vm.log[i],15);
}
void row(int y,vector<string> cols,bool title=false){
    int w=1152/(int)cols.size();
    if(title)box(22,y,1152,31,true);
    for(int i=0;i<(int)cols.size();i++)txt(23+w*i,y,w-2,cols[i],15,title,title,true);
}
void details(){
    txt(22,260,1150,"进程与页表    /    点击进程选择，滚轮翻页，点击页表行查看字节。D 为修改位，A 为访问位。",17,true);
    int base=max(1,selected-4);int i=0;
    int last=vm.stats.empty()?1:vm.stats.rbegin()->first;
    btn(22,304,46,"‹",[]{selected=max(1,selected-6);scroll=0;});
    for(int id=base;id<=last&&i<10;id++,i++)btn(75+i*104,304,98,pid(id)+" "+desc(id),[id]{selected=id;scroll=0;},selected==id);
    btn(1124,304,50,"›",[last]{selected=min(last,selected+6);scroll=0;});
    if(!vm.stats.count(selected))return;
    auto a=vm.stats[selected];
    txt(22,347,1150,pid(selected)+"    访存 "+to_string(a.accesses)+"     缺页 "+to_string(a.faults)+"     缺页率 "+percent(a.faults,a.accesses)+
        "     置换 "+to_string(a.replacements)+"     写回 "+to_string(a.writes)+"     TLB 命中 "+to_string(a.hits));
    if(!vm.tasks.count(selected)){txt(22,400,900,"已结束，资源已回收。统计数据保留至系统重置。");return;}
    auto& t=vm.tasks.at(selected);
    txt(22,380,1150,"虚拟空间 "+to_string(t.job.size)+" B     已完成 "+to_string(t.pc)+" / "+to_string(t.job.ops.size())+
        " 条指令      "+(t.retry?"等待重试":""));
    row(420,{"虚拟页","存在位","页框","交换槽","A","D","最近使用","调入时刻"},true);
    scroll=min(scroll,max(0,(int)t.pages.size()-10));
    for(int j=scroll;j<min(scroll+10,(int)t.pages.size());j++){
        auto p=t.pages[j];int f=p.frame;
        int top=456+(j-scroll)*31;
        buttons.push_back({{22,top,1174,top+31},[id=selected,j]{inspectBytes(id,j);}});
        row(456+(j-scroll)*31,{to_string(j),f>=0?"1":"0",f<0?"—":to_string(f),to_string(p.slot),
            to_string(p.accessed),to_string(p.dirty),f<0?"—":to_string(vm.frames[f].last),f<0?"—":to_string(vm.frames[f].arrived)});
    }
}
void comparisons(){
    btn(22,268,176,"对比当前脚本",[]{compare(false);},true);
    btn(210,268,190,"Belady 异常演示",[]{compare(true);});
    btn(412,268,150,"导出 CSV",exportData);
    txt(22,314,1150,comparison.empty()?"选择对照方式。各算法使用独立内存和交换文件。":comparison);
    row(360,{"算法 / 帧数","访问","缺页","缺页率","置换","读盘","写回","TLB命中","时钟"},true);
    for(int j=0;j<(int)rows.size();j++){
        auto r=rows[j];auto s=r.s;
        row(399+j*34,{r.name,to_string(s.accesses),to_string(s.faults),percent(s.faults,s.accesses),
            to_string(s.replacements),to_string(s.reads),to_string(s.writes),to_string(s.hits),to_string(r.ticks)});
    }
    txt(22,745,1140,"读盘、写回仅计调页 I/O。多进程比较要求全部脚本能同时装入交换区。",14);
}
void settings(){
    txt(22,268,1100,"新系统参数    /    应用后清空原现场。可先保存快照。",18,true);
    for(int i=0;i<5;i++)btn(22+146*i,320,134,names[i],[i]{draft.policy=Policy(i);},draft.policy==i);
    int y=382;
    auto field=[&](string label,int* value,int low,int high,bool power=false){
        txt(22,y,300,label,17);
        btn(340,y,42,"−",[=]{*value=max(low,power?*value/2:*value-1);});
        txt(388,y,74,to_string(*value),17,true,false,true);
        btn(465,y,42,"+",[=]{*value=min(high,power?*value*2:*value+1);});
        y+=49;
    };
    field("页面大小 / B",&draft.bytes,16,128,true);
    field("物理页框数",&draft.frames,1,16);
    field("外存交换槽数",&draft.slots,1,128);
    field("时间片 / 成功指令",&draft.quantum,1,100);
    field("磁盘延迟 / tick",&draft.latency,1,10);
    field("TLB 容量 / 0 关闭",&draft.tlb,0,16);
    txt(580,383,600,"C 32 W 5 77 R 5",22,true);
    txt(580,429,600,"创建 32 字节进程，向地址 5 写入 77，再读回。");
    txt(580,478,605,"单步推进一个时钟，缺页时保留指令，调入后重试。");
    txt(580,527,600,"Clock+ 优先淘汰未访问的干净页。");
    txt(580,576,600,"OPT 使用未来引用，仅允许一个存活进程。");
    txt(580,625,600,"算例会加载指定配置；自定义参数请使用输入框。");
    btn(580,686,270,draft.trap?"越界：运行时终止进程":"越界：创建时拒绝",[]{draft.trap=!draft.trap;},draft.trap);
    btn(22,696,190,"应用并重置",[]{if(replaceOK()){vm=Machine(draft);changed();note="新配置已生效";}},true);
    btn(226,696,140,"默认参数",[]{draft=Config{};});
}
void draw(HDC target){
    dc=CreateCompatibleDC(target);
    auto bmp=CreateCompatibleBitmap(target,width,height);
    auto old=SelectObject(dc,bmp);
    PatBlt(dc,0,0,width,height,WHITENESS);SetBkMode(dc,TRANSPARENT);
    buttons.clear();
    txt(20,12,450,"页式虚拟存储管理系统",27,true,false,false,44);
    txt(395,19,240,"T "+to_string(vm.tick)+"    /    "+(running?"运行中":"已暂停"),16);
    const string tabs[]={"运行总览","进程页表","算法对照","系统设置"};
    for(int j=0;j<4;j++)btn(656+j*132,17,126,tabs[j],[j]{tab=j;scroll=0;if(j>=2)pauseRun();if(!selected&&!vm.stats.empty())selected=1;},tab==j);
    btn(20,76,124,"单步  F6",[]{pauseRun();stepOnce();},true);
    btn(152,76,130,running?"暂停  F5":"运行  F5",toggle);
    btn(290,76,94,"运行 10",[]{pauseRun();for(int i=0;i<10&&!vm.tasks.empty();i++)stepOnce();});
    btn(392,76,106,to_string(interval)+" ms",[]{interval=interval==500?150:interval==150?1000:500;if(running)SetTimer(win,1,interval,nullptr);});
    btn(520,76,106,"换页读回",[]{example(0);});
    btn(634,76,106,"进程隔离",[]{example(1);});
    btn(748,76,106,"经典序列",[]{example(2);});
    btn(878,76,94,"保存",[]{snapshot(true);});
    btn(980,76,94,"恢复",[]{snapshot(false);});
    btn(1082,76,98,"重置",[]{if(replaceOK()){vm=Machine(vm.cfg);changed();note="已重置";}});
    box(20,126,840,42);
    btn(872,126,145,"创建进程  ↵",submit,true,42);
    btn(1028,126,152,"清空输入",[]{SetWindowTextW(edit,L"");SetFocus(edit);},false,42);
    metrics();
    if(tab==0)overview();else if(tab==1)details();else if(tab==2)comparisons();else settings();
    box(0,783,W,37,true);txt(22,786,1155,note,15,false,true);
    BitBlt(target,0,0,width,height,dc,0,0,SRCCOPY);
    SelectObject(dc,old);DeleteObject(bmp);DeleteDC(dc);
}
int preview(){
    width=W;height=H;auto base=GetDC(win);auto dest=CreateCompatibleDC(base);
    BITMAPINFO bi{};auto& h=bi.bmiHeader;h.biSize=sizeof h;h.biWidth=W;h.biHeight=-H;
    h.biPlanes=1;h.biBitCount=32;void* bits=nullptr;
    auto bitmap=CreateDIBSection(dest,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    auto old=SelectObject(dest,bitmap);example(0);for(int i=0;i<24;i++)stepOnce();selected=1;
    compare(true);
    for(tab=0;tab<4;tab++){
        draw(dest);SetViewportOrgEx(dest,30,136,nullptr);SendMessageW(edit,WM_PRINTCLIENT,(WPARAM)dest,PRF_CLIENT);SetViewportOrgEx(dest,0,0,nullptr);GdiFlush();
        ofstream("preview"+to_string(tab)+".raw",ios::binary).write((char*)bits,W*H*4);
    }
    SelectObject(dest,old);DeleteObject(bitmap);DeleteDC(dest);ReleaseDC(win,base);return 0;
}

#include "core.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(PAGE_BITS >= 0 && FRAME_BITS >= 0 && SLOT_BITS >= 0, "Invalid bit width");
_Static_assert(SLOT_BITS + FRAME_BITS < 32, "Page table entry exceeds 32 bits");
_Static_assert(PAGE_SIZE % INSTRUCTION_SIZE == 0, "Instructions must fit within a page");
_Static_assert(MAX_VIRTUAL_SIZE <= UINT16_MAX + 1u, "Instruction addresses must fit in 16 bits");
_Static_assert(MAX_VIRTUAL_PAGES > 0 && MAX_PROCESS_COUNT > 0 && TIME_SLICE > 0,
               "Process limits and time slice must be positive");
_Static_assert(MAX_VIRTUAL_PAGES <= INT_MAX / PAGE_SIZE &&
               FRAME_COUNT <= INT_MAX / PAGE_SIZE && SWAP_SLOT_COUNT <= INT_MAX / PAGE_SIZE,
               "Storage sizes must fit in C11 enum constants");

typedef struct PCB {
    int pid;
    size_t virtualSize;
    size_t pageCount;
    uint32_t *pages;
    size_t pc;
    struct PCB *next;
} PCB;

_Static_assert((int)REPLACE_POLICY == FIFO || (int)REPLACE_POLICY == LRU ||
               (int)REPLACE_POLICY == CLOCK,
               "Invalid page replacement policy");

enum { REF_MASK = 1u };
enum { OP_READ = 1, OP_WRITE = 2, OP_HALT = 3 };

typedef struct Frame {
    PCB *owner;
    size_t page;
    struct Frame *prev;
    struct Frame *next;
    size_t info;
} Frame;

typedef struct {
    DiskIo disk;
    PCB *readyHead; //RR算法仅一个就绪队列
    PCB *readyTail;
    PCB *current;
    unsigned ticksLeft;
    size_t tick;
    uint64_t pidMap[PID_MAP_SIZE];
    uint64_t frameMap[FRAME_MAP_SIZE];
    uint64_t swapMap[SLOT_MAP_SIZE];
    Frame frames[FRAME_COUNT];
    Frame *freeHead;
    Frame *usedHead;
    Frame *usedTail;
    Policy policy;
    Frame *clockHand;
    uint8_t memory[MEMORY_SIZE];
} Core;

static Core core;

//工具函数
static void setBit(uint64_t *map, size_t index) //将位示图的指定位设为1
{
    map[index / WORD_BITS] |= UINT64_C(1) << (index % WORD_BITS);
}

static void clearBit(uint64_t *map, size_t index) //位示图指定位清0
{
    map[index / WORD_BITS] &= ~(UINT64_C(1) << (index % WORD_BITS));
}

static size_t findFree(const uint64_t *map, size_t count) //从bitmap中找到一个空闲位置
{
    for (size_t base = 0; base < count; base += WORD_BITS) {
        if (map[base / WORD_BITS] == UINT64_MAX) {
            continue;
        }
        for (size_t index = base; index < count && index < base + WORD_BITS; ++index) {
            if (!testBit(map, index)) {
                return index;
            }
        }
    }
    return count;
}

static size_t allocBit(uint64_t *map, size_t count) //从位示图中找到一个空闲位置并置1
{
    size_t index = findFree(map, count);
    if (index < count) {
        setBit(map, index);
    }
    return index;
}

//分页内存管理数据结构及其函数
//双链表管理
static void deleteNode(Frame **head, Frame **tail, Frame *f) //从双向链表删除节点
{
    if (f->prev != NULL) {
        f->prev->next = f->next;
    } else {
        *head = f->next;
    }
    if (f->next != NULL) {
        f->next->prev = f->prev;
    } else {
        *tail = f->prev;
    }
    f->prev = NULL;
    f->next = NULL;
}

static void pushBackNode(Frame **head, Frame **tail, Frame *f) //从双向链表尾部追加，适用于入队
{
    f->prev = *tail;
    f->next = NULL;
    if (*tail != NULL) {
        (*tail)->next = f;
    } else {
        *head = f;
    }
    *tail = f;
}

//单链表（链表栈）管理
static void pushSNode(Frame **head, Frame *f) //单链表入栈
{
    f->next = *head;
    *head = f;
}

static Frame *popSNode(Frame **head) //单链表出栈
{
    Frame *f = *head;
    *head = f->next;
    f->next = NULL;
    return f;
}

//置换算法管理
static void onAllocate(Frame *f) //空闲页框被分配
{
    pushBackNode(&core.usedHead, &core.usedTail, f);
    switch (core.policy) {
    case CLOCK:
        if (core.clockHand == NULL) {
            core.clockHand = f;
        }
        break;
    default:
        break;
    }
}

static void onReplace(Frame *f) //占用页框被换出
{
    switch (core.policy) {
    case FIFO:
    case LRU:
        deleteNode(&core.usedHead, &core.usedTail, f);
        pushBackNode(&core.usedHead, &core.usedTail, f);
        break;
    case CLOCK:
        core.clockHand = f->next != NULL ? f->next : core.usedHead;
        break;
    }
}

static void onAccess(Frame *f) //页框被访问
{
    switch (core.policy) {
    case FIFO:
        break;
    case LRU:
        if (f != core.usedTail) {
            deleteNode(&core.usedHead, &core.usedTail, f);
            pushBackNode(&core.usedHead, &core.usedTail, f);
        }
        break;
    case CLOCK:
        f->info |= REF_MASK;
        break;
    }
}

static void onRelease(Frame *f) //页框在进程销毁时被释放
{
    Frame *next = f->next;
    deleteNode(&core.usedHead, &core.usedTail, f);
    switch (core.policy) {
    case CLOCK:
        if (core.clockHand == f) {
            core.clockHand = next != NULL ? next : core.usedHead;
        }
        break;
    default:
        break;
    }
}

static Frame *selectVictim(void) //按照置换算法，选择页框换出
{
    switch (core.policy) {
    case FIFO:
    case LRU:
        return core.usedHead;
    case CLOCK:
        while (core.clockHand->info & REF_MASK) {
            Frame *f = core.clockHand;
            f->info &= ~(size_t)REF_MASK;
            core.clockHand = f->next != NULL ? f->next : core.usedHead;
        }
        return core.clockHand;
    }
    return NULL;
}

//物理页框管理
static void initFrames(void) //初始化分页管理数据结构
{
    core.policy = (Policy)REPLACE_POLICY;
    for (size_t i = FRAME_COUNT; i > 0; --i) {
        pushSNode(&core.freeHead, &core.frames[i - 1]);
    }
}

static void bindFrame(Frame *f, PCB *process, size_t page) //设置归属关系，位示图
{
    size_t frameIndex = f - core.frames;
    f->owner = process;
    f->page = page;
    process->pages[page] |= ((uint32_t)frameIndex << SLOT_BITS) | PRESENT_MASK;
    setBit(core.frameMap, frameIndex);
}

static void unbindFrame(Frame *f) //仅清除归属关系，置换信息info
{
    f->owner->pages[f->page] &= SLOT_MASK;
    f->owner = NULL;
    f->page = 0;
    f->info = 0;
}

static void releaseFrame(Frame *f) //销毁页面，适用于进程终止释放页框资源
{
    size_t frameIndex = f - core.frames;
    unbindFrame(f);
    clearBit(core.frameMap, frameIndex);
    memset(core.memory + frameIndex * PAGE_SIZE, 0, PAGE_SIZE);
    onRelease(f);
    pushSNode(&core.freeHead, f);
}

static int evictFrame(Frame *f) //换出页面
{
    //先将页面写回到外存对换槽，再清除归属关系和置换信息info。
    size_t slot = f->owner->pages[f->page] & SLOT_MASK;
    size_t index = f - core.frames;
    if (!core.disk.writePage(core.disk.context, slot, core.memory + index * PAGE_SIZE)) {
        return 0;
    }
    unbindFrame(f);
    onReplace(f);
    return 1;
}

static Frame *getFrame(AccessInfo *out) //申请可用页框，空闲链表为空时需要换出页面
{
    if (core.freeHead != NULL) {
        Frame *f = popSNode(&core.freeHead);
        onAllocate(f);
        return f;
    }

    Frame *f = selectVictim();
    FrameInfo victim = {f->owner->pid, f->page};
    if (!evictFrame(f)) {
        return NULL;
    }
    out->victim = victim;
    return f;
}

//内存页面访问和管理
static int loadPage(PCB *process, size_t page, AccessInfo *out) //缺页中断
{
    size_t slot = process->pages[page] & SLOT_MASK;
    uint8_t incoming[PAGE_SIZE];

    if (!core.disk.readPage(core.disk.context, slot, incoming)) {
        return 0;
    }
    Frame *f = getFrame(out);
    if (f == NULL) {
        return 0;
    }

    memcpy(core.memory + (f - core.frames) * PAGE_SIZE, incoming, PAGE_SIZE);
    bindFrame(f, process, page);
    return 1;
}

static int translate(PCB *process, size_t address, size_t *physical, AccessInfo *out) //虚拟地址转换为物理地址，必要时触发缺页中断
{
    size_t page = address >> PAGE_BITS;
    size_t offset = address & OFFSET_MASK;

    out->address = address;
    out->fault = (process->pages[page] & PRESENT_MASK) == 0;
    if (out->fault && !loadPage(process, page, out)) {
        return 0;
    }
    out->frame = (process->pages[page] & FRAME_MASK) >> SLOT_BITS;
    *physical = out->frame * PAGE_SIZE + offset;
    onAccess(&core.frames[out->frame]);
    return 1;
}

static int readMemory(PCB *process, size_t address, uint8_t *bytes, size_t size, AccessInfo *out) //读取同一页面内指定长度的数据
{
    size_t physical;
    if (address >= process->virtualSize || size > process->virtualSize - address ||
        size > PAGE_SIZE - (address & OFFSET_MASK) || !translate(process, address, &physical, out)) {
        return 0;
    }
    memcpy(bytes, core.memory + physical, size);
    return 1;
}

static int writeMemory(PCB *process, size_t address, const uint8_t *bytes, size_t size, AccessInfo *out) //写入同一页面内指定长度的数据
{
    size_t physical;
    if (address >= process->virtualSize || size > process->virtualSize - address ||
        size > PAGE_SIZE - (address & OFFSET_MASK) || !translate(process, address, &physical, out)) {
        return 0;
    }
    memcpy(core.memory + physical, bytes, size);
    return 1;
}

//进程管理
static void enqueue(PCB *process) //进程入就绪队列队尾
{
    process->next = NULL;
    if (core.readyTail != NULL) {
        core.readyTail->next = process;
    } else {
        core.readyHead = process;
    }
    core.readyTail = process;
}

static PCB *dequeue(void) //就绪队列队头进程出队
{
    PCB *process = core.readyHead;
    if (process != NULL) {
        core.readyHead = process->next;
        if (core.readyHead == NULL) {
            core.readyTail = NULL;
        }
        process->next = NULL;
    }
    return process;
}

static void destroy(PCB *process) //销毁进程
{
    for (size_t page = 0; page < process->pageCount; ++page) {
        uint32_t entry = process->pages[page];
        if (entry & PRESENT_MASK) {
            size_t frame = (entry & FRAME_MASK) >> SLOT_BITS;
            releaseFrame(&core.frames[frame]);
        }
        clearBit(core.swapMap, entry & SLOT_MASK);
    }
    if (process->pid > 0) {
        clearBit(core.pidMap, (size_t)process->pid - 1);
    }
    free(process->pages);
    free(process);
}

static void clearProcesses(void) //全程序停止运行前销毁所有动态内存
{
    if (core.current != NULL) {
        destroy(core.current);
        core.current = NULL;
    }
    while (core.readyHead != NULL) {
        destroy(dequeue());
    }
}

static int loadProgram(PCB *process, const Program *program) //装载可执行程序，将代码和清零的数据空间按页写入外存对换槽
{
    for (size_t page = 0; page < process->pageCount; ++page) {
        uint8_t bytes[PAGE_SIZE] = {0};
        size_t offset = page * PAGE_SIZE;
        if (offset < program->codeSize) {
            size_t size = program->codeSize - offset;
            memcpy(bytes, program->code + offset, size < PAGE_SIZE ? size : PAGE_SIZE);
        }
        size_t slot = process->pages[page] & SLOT_MASK;
        if (!core.disk.writePage(core.disk.context, slot, bytes)) {
            return 0;
        }
    }
    return 1;
}

int createProcess(const Program *program) //创建进程
{
    PCB *process;
    size_t pageCount;
    //校验
    if (core.disk.writePage == NULL || program == NULL || program->code == NULL ||
        program->codeSize == 0 || program->codeSize % INSTRUCTION_SIZE != 0 ||
        program->codeSize > MAX_VIRTUAL_SIZE || program->dataSize > MAX_VIRTUAL_SIZE - program->codeSize) {
        return CREATE_INVALID;
    }
    size_t virtualSize = program->codeSize + program->dataSize;
    for (size_t pc = 0; pc < program->codeSize; pc += INSTRUCTION_SIZE) {
        const uint8_t *bytes = program->code + pc;
        size_t address = ((size_t)bytes[1] << 8) | bytes[2];
        if (pc + INSTRUCTION_SIZE == program->codeSize) {
            if (bytes[0] != OP_HALT) {
                return CREATE_INVALID;
            }
        } else if ((bytes[0] != OP_READ && bytes[0] != OP_WRITE) ||
                   address < program->codeSize || address >= virtualSize) {
            return CREATE_INVALID;
        }
    }
    //分配PCB
    process = calloc(1, sizeof(*process));
    if (process == NULL) {
        return CREATE_MEMORY;
    }
    //分配页表
    process->pc = 0;
    process->virtualSize = virtualSize;
    pageCount = (process->virtualSize + PAGE_SIZE - 1) / PAGE_SIZE;
    process->pages = malloc(pageCount * sizeof(*process->pages));
    if (process->pages == NULL) {
        destroy(process);
        return CREATE_MEMORY;
    }
    //分配外存对换槽
    for (size_t page = 0; page < pageCount; ++page) {
        size_t slot = allocBit(core.swapMap, SWAP_SLOT_COUNT);
        if (slot == SWAP_SLOT_COUNT) {
            destroy(process);
            return CREATE_FULL;
        }
        process->pages[page] = (uint32_t)slot;
        ++process->pageCount;
    }
    //在外存对换槽装载程序
    if (!loadProgram(process, program)) {
        destroy(process);
        return CREATE_IO;
    }
    //分配PID
    size_t pidIndex = allocBit(core.pidMap, MAX_PROCESS_COUNT);
    if (pidIndex == MAX_PROCESS_COUNT) {
        destroy(process);
        return CREATE_PID_FULL;
    }
    process->pid = (int)pidIndex + 1;
    enqueue(process);
    return process->pid;
}

//核心管理，运行，交互
int init(DiskIo disk) //初始化内核
{
    
    if (disk.readPage == NULL || disk.writePage == NULL) {
        return 0;
    }
    clearProcesses();
    core = (Core){0};
    core.disk = disk;
    initFrames();
    return 1;
}
static void capture(Snapshot *snapshot) //获取内核快照，包含物理内存数据和两张位示图，对换区数据由外围程序读取
{
    snapshot->tick = core.tick;
    memcpy(snapshot->frameMap, core.frameMap, sizeof(core.frameMap));
    memcpy(snapshot->swapMap, core.swapMap, sizeof(core.swapMap));
    memcpy(snapshot->memory, core.memory, MEMORY_SIZE);
    for (size_t frame = 0; frame < FRAME_COUNT; ++frame) {
        Frame mapping = core.frames[frame];
        if (mapping.owner != NULL) {
            snapshot->frames[frame] = (FrameInfo){mapping.owner->pid, mapping.page};
        }
    }
}

static void captureProcess(State *state, const PCB *process) //追加当前进程的状态以供输出
{
    ProcessState *out = &state->processes[state->processCount++];

    out->pid = process->pid;
    out->pc = process->pc;
    out->pageCount = process->pageCount;
    for (size_t page = 0; page < process->pageCount; ++page) {
        uint32_t entry = process->pages[page];
        out->pages[page] = (PageState){
            (entry & PRESENT_MASK) != 0,
            (entry & FRAME_MASK) >> SLOT_BITS,
            entry & SLOT_MASK
        };
    }
}

static void inspect(State *state) //获取系统状态以供输出
{
    state->tick = core.tick;
    memcpy(state->frameMap, core.frameMap, sizeof(core.frameMap));
    memcpy(state->swapMap, core.swapMap, sizeof(core.swapMap));
    if (core.current != NULL) {
        captureProcess(state, core.current);
    }
    /* Each live process holds at least one swap slot. */
    for (const PCB *process = core.readyHead; process != NULL; process = process->next) {
        captureProcess(state, process);
    }
}

static int execute(PCB *process, StepResult *out) //取指、译码并执行当前机器指令，记录执行结果
{
    uint8_t bytes[INSTRUCTION_SIZE];
    out->pc = process->pc;
    if (!readMemory(process, process->pc, bytes, INSTRUCTION_SIZE, &out->fetch)) {
        return 0;
    }
    out->address = ((size_t)bytes[1] << 8) | bytes[2];
    switch (bytes[0]) {
    case OP_READ:
        out->op = 'R';
        return readMemory(process, out->address, &out->value, 1, &out->access);
    case OP_WRITE:
        out->op = 'W';
        out->value = bytes[3];
        return writeMemory(process, out->address, &out->value, 1, &out->access);
    case OP_HALT:
        out->op = 'H';
        out->finished = 1;
        return 1;
    default:
        return 0;
    }
}

StepStatus step(StepAction action, StepResult *out) //执行下一条指令、获取系统状态或停止运行
{
    PCB *process;

    *out = (StepResult){0};
    out->tick = core.tick;
    if (action == STEP_INSPECT) {
        inspect(&out->state);
        capture(&out->snapshot);
        return STEP_INSPECTED;
    }
    if (action == STEP_STOP) {
        out->hadProcesses = core.current != NULL || core.readyHead != NULL;
        capture(&out->snapshot);
        inspect(&out->state);
        clearProcesses();
        return STEP_STOPPED;
    }
    //进程调度取得一个进程
    if (core.current == NULL) {
        core.current = dequeue();
        core.ticksLeft = TIME_SLICE;
    }
    process = core.current;
    if (process == NULL) {
        return STEP_IDLE;
    }
    //执行进程下一条指令
    out->pid = process->pid;
    if (!execute(process, out)) {
        return STEP_IO;
    }
    //执行完毕，更新系统计时，更新指令指针
    out->tick = ++core.tick;
    --core.ticksLeft;
    if (out->finished) { //进程结束退出
        capture(&out->snapshot);
        inspect(&out->state);
        destroy(process);
        core.current = NULL;
    } else {
        process->pc += INSTRUCTION_SIZE;
        if (core.ticksLeft == 0) {
            out->sliceEnded = 1;
            enqueue(process);
            core.current = NULL;
        }
    }
    return STEP_DONE;
}

//程序编译
static int checkProgram(size_t dataSize, const Command *commands, size_t count) //检查指令序列、数据相对地址及程序大小
{
    if (commands == NULL || count == 0 || count > MAX_VIRTUAL_SIZE / INSTRUCTION_SIZE ||
        dataSize > MAX_VIRTUAL_SIZE - count * INSTRUCTION_SIZE || commands[count - 1].op != 'H') {
        return 0;
    }
    for (size_t i = 0; i < count - 1; ++i) {
        if ((commands[i].op != 'R' && commands[i].op != 'W') || commands[i].address >= dataSize) {
            return 0;
        }
    }
    return 1;
}

static void relocate(Command *cmd, size_t codeSize) //对访存指令中的数据地址进行重定位
{
    if (cmd->op != 'H') {
        cmd->address += codeSize;
    }
}

static void encodeInstruction(const Command *cmd, uint8_t *bytes) //将指令编码为4B二进制机器指令，地址高字节在前
{
    bytes[0] = cmd->op == 'R' ? OP_READ : cmd->op == 'W' ? OP_WRITE : OP_HALT;
    bytes[1] = cmd->op == 'H' ? 0 : (uint8_t)(cmd->address >> 8);
    bytes[2] = cmd->op == 'H' ? 0 : (uint8_t)cmd->address;
    bytes[3] = cmd->op == 'W' ? cmd->value : 0;
}

int compileProgram(size_t dataSize, const Command *commands, size_t count, Program *program) //编译源程序，生成可执行程序
{
    if (program == NULL || !checkProgram(dataSize, commands, count)) {
        return CREATE_INVALID;
    }
    size_t codeSize = count * INSTRUCTION_SIZE;
    uint8_t *code = malloc(codeSize);
    if (code == NULL) {
        return CREATE_MEMORY;
    }
    for (size_t i = 0; i < count; ++i) {
        Command cmd = commands[i];
        relocate(&cmd, codeSize);
        encodeInstruction(&cmd, code + i * INSTRUCTION_SIZE);
    }
    *program = (Program){codeSize, dataSize, code};
    return 0;
}

void freeProgram(Program *program) //释放可执行程序占用的实机内存
{
    free(program->code);
    *program = (Program){0};
}

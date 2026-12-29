#include "core.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(PAGE_BITS >= 0 && FRAME_BITS >= 0 && SLOT_BITS >= 0, "Invalid bit width");
_Static_assert(SLOT_BITS + FRAME_BITS < 32, "Page table entry exceeds 32 bits");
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
    Command *scriptHead;
    Command *nextCmd;
    struct PCB *next;
} PCB;

typedef struct {
    PCB *owner;
    size_t page;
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
    size_t fifo[FRAME_COUNT]; //FIFO置换算法队列采用循环顺序表数据结构
    size_t fifoHead;
    size_t fifoCount;
    uint8_t memory[MEMORY_SIZE];
} Core;

static Core core;

//工具函数


static void setBit(uint64_t *map, size_t index)
{
    map[index / WORD_BITS] |= UINT64_C(1) << (index % WORD_BITS);
}

static void clearBit(uint64_t *map, size_t index)
{
    map[index / WORD_BITS] &= ~(UINT64_C(1) << (index % WORD_BITS));
}

static size_t findFree(const uint64_t *map, size_t count)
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

static size_t allocBit(uint64_t *map, size_t count)
{
    size_t index = findFree(map, count);
    if (index < count) {
        setBit(map, index);
    }
    return index;
}

//具体操作函数
static void enqueue(PCB *process)
{
    process->next = NULL;
    if (core.readyTail != NULL) {
        core.readyTail->next = process;
    } else {
        core.readyHead = process;
    }
    core.readyTail = process;
}

static PCB *dequeue(void)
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

static void pushFrame(size_t frame) // FIFO 页框入队
{
    size_t tail = (core.fifoHead + core.fifoCount) % FRAME_COUNT;
    core.fifo[tail] = frame;
    ++core.fifoCount;
}

static size_t popFrame(void) //FIFO 页框出队
{
    size_t frame = core.fifo[core.fifoHead];
    core.fifoHead = (core.fifoHead + 1) % FRAME_COUNT;
    --core.fifoCount;
    return frame;
}

static void destroy(PCB *process) //销毁进程
{
    /* Rotate once through the queue, keeping surviving frames in FIFO order. */
    size_t count = core.fifoCount;
    for (size_t index = 0; index < count; ++index) {
        size_t frame = popFrame();
        if (core.frames[frame].owner == process) {
            memset(core.memory + frame * PAGE_SIZE, 0, PAGE_SIZE);
            core.frames[frame] = (Frame){0};
            clearBit(core.frameMap, frame);
        } else {
            pushFrame(frame);
        }
    }

    for (size_t page = 0; page < process->pageCount; ++page) {
        clearBit(core.swapMap, process->pages[page] & SLOT_MASK);
    }
    if (process->pid > 0) {
        clearBit(core.pidMap, (size_t)process->pid - 1);
    }
    free(process->scriptHead);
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

int init(DiskIo disk)
{
    if (disk.readPage == NULL || disk.writePage == NULL) {
        return 0;
    }
    clearProcesses();
    core = (Core){0};
    core.disk = disk;
    return 1;
}

int createProcess(size_t virtualSize, const Command *commands, size_t count) //创建进程
{
    PCB *process;
    size_t pageCount;
    const uint8_t zeroPage[PAGE_SIZE] = {0};
    //校验
    if (core.disk.writePage == NULL || virtualSize == 0 ||
        virtualSize > MAX_VIRTUAL_SIZE || commands == NULL || count == 0 ||
        count > SIZE_MAX / sizeof(*commands)) {
        return CREATE_INVALID;
    }
    for (size_t index = 0; index < count; ++index) {
        if ((commands[index].op != 'R' && commands[index].op != 'W') ||
            commands[index].address >= virtualSize) {
            return CREATE_INVALID;
        }
    }
    //分配PCB
    process = calloc(1, sizeof(*process));
    if (process == NULL) {
        return CREATE_MEMORY;
    }
    //分配指令内存以及页表，注意指令内存是连续空间，采用简便的实现
    process->virtualSize = virtualSize;
    pageCount = (process->virtualSize + PAGE_SIZE - 1) / PAGE_SIZE;
    process->pages = malloc(pageCount * sizeof(*process->pages));
    process->scriptHead = malloc(count * sizeof(*process->scriptHead));
    if (process->pages == NULL || process->scriptHead == NULL) {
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
        if (!core.disk.writePage(core.disk.context, slot, zeroPage)) {
            destroy(process);
            return CREATE_IO;
        }
    }
    //初始化指令
    for (size_t index = 0; index < count; ++index) {
        Command *node = &process->scriptHead[index];
        *node = (Command){commands[index].op, commands[index].address,
                          commands[index].value, NULL};
        if (index + 1 < count) {
            node->next = node + 1;
        }
    }
    size_t pidIndex = allocBit(core.pidMap, MAX_PROCESS_COUNT);
    if (pidIndex == MAX_PROCESS_COUNT) {
        destroy(process);
        return CREATE_PID_FULL;
    }
    process->pid = (int)pidIndex + 1;
    process->nextCmd = process->scriptHead;
    enqueue(process);
    return process->pid;
}

static int loadPage(PCB *process, size_t page, StepResult *out) //缺页中断
{
    uint32_t *entry = &process->pages[page];
    size_t frame = findFree(core.frameMap, FRAME_COUNT);
    uint8_t incoming[PAGE_SIZE];
    int evict = frame == FRAME_COUNT;

    if (!core.disk.readPage(core.disk.context, *entry & SLOT_MASK, incoming)) {
        return 0;
    }
    if (evict) {
        frame = core.fifo[core.fifoHead];
        Frame old = core.frames[frame];
        uint32_t *oldEntry = &old.owner->pages[old.page];
        size_t slot = *oldEntry & SLOT_MASK;
        if (!core.disk.writePage(core.disk.context, slot,
                                 core.memory + frame * PAGE_SIZE)) {
            return 0;
        }
        *oldEntry = (uint32_t)slot;
        out->victim = (FrameInfo){old.owner->pid, old.page};
        popFrame();
    }

    memcpy(core.memory + frame * PAGE_SIZE, incoming, PAGE_SIZE);
    *entry = (*entry & SLOT_MASK) | ((uint32_t)frame << SLOT_BITS) | PRESENT_MASK;
    core.frames[frame] = (Frame){process, page};
    setBit(core.frameMap, frame);
    pushFrame(frame);
    return 1;
}

static int accessMemory(PCB *process, const Command *cmd, StepResult *out) //按照当前机器指令访存
{
    size_t page = cmd->address >> PAGE_BITS;
    size_t offset = cmd->address & OFFSET_MASK;
    uint8_t *cell;

    out->fault = (process->pages[page] & PRESENT_MASK) == 0;
    if (out->fault && !loadPage(process, page, out)) {
        return 0;
    }
    out->frame = (process->pages[page] & FRAME_MASK) >> SLOT_BITS;
    cell = &core.memory[out->frame * PAGE_SIZE + offset];
    if (cmd->op == 'W') {
        *cell = cmd->value;
    }
    out->value = *cell;
    return 1;
}

static void capture(Snapshot *snapshot) //获取快照，快照和下面状态区别在于包括内存和外存中的数据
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

StepStatus step(StepAction action, StepResult *out)
{
    PCB *process;
    Command *cmd;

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
    //执行进程下一条指令（访存指令）
    cmd = process->nextCmd;
    out->pid = process->pid;
    out->op = cmd->op;
    out->address = cmd->address;
    if (!accessMemory(process, cmd, out)) {
        return STEP_IO;
    }

    out->tick = ++core.tick;
    process->nextCmd = cmd->next;
    --core.ticksLeft;
    if (process->nextCmd == NULL) { //进程结束退出
        out->finished = 1;
        capture(&out->snapshot);
        inspect(&out->state);
        destroy(process);
        core.current = NULL;
    } else if (core.ticksLeft == 0) {
        out->sliceEnded = 1;
        enqueue(process);
        core.current = NULL;
    }
    return STEP_DONE;
}

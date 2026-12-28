#include "core.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum {
    SLOT_BITS = 5,
    FRAME_BITS = 3,
    SLOT_MASK = (1u << SLOT_BITS) - 1u,
    FRAME_MASK = (1u << FRAME_BITS) - 1u,
    PRESENT = 1u << (SLOT_BITS + FRAME_BITS)
};

_Static_assert(SWAP_SLOT_COUNT <= SLOT_MASK + 1u, "Increase SLOT_BITS");
_Static_assert(FRAME_COUNT <= FRAME_MASK + 1u, "Increase FRAME_BITS");
_Static_assert(SWAP_SLOT_COUNT <= 32 && FRAME_COUNT <= 32, "Increase bitmap width");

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
    unsigned nextPid;
    uint32_t frameMap;
    uint32_t swapMap;
    Frame frames[FRAME_COUNT]; 
    size_t fifo[FRAME_COUNT]; //FIFO置换算法队列采用循环顺序表数据结构
    size_t fifoHead;
    size_t fifoCount;
    uint8_t memory[MEMORY_SIZE];
} Core;

static Core core;

//工具函数
static uint32_t bit(size_t index)
{
    return UINT32_C(1) << index;
}

static size_t findFree(uint32_t map, size_t count) //从bitmap中找到一个空闲位置，适用于位示图表示法，包括对换槽管理和页框管理
{
    for (size_t index = 0; index < count; ++index) {
        if ((map & bit(index)) == 0) {
            return index;
        }
    }
    return count;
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
            core.frameMap &= ~bit(frame);
        } else {
            pushFrame(frame);
        }
    }

    for (size_t page = 0; page < process->pageCount; ++page) {
        core.swapMap &= ~bit(process->pages[page] & SLOT_MASK);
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
    core.nextPid = 1;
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
        count > SIZE_MAX / sizeof(*commands) || core.nextPid > INT_MAX) {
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
        size_t slot = findFree(core.swapMap, SWAP_SLOT_COUNT);
        if (slot == SWAP_SLOT_COUNT) {
            destroy(process);
            return CREATE_FULL;
        }
        if (!core.disk.writePage(core.disk.context, slot, zeroPage)) {
            destroy(process);
            return CREATE_IO;
        }
        process->pages[page] = (uint32_t)slot;
        core.swapMap |= bit(slot);
        ++process->pageCount;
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
    process->pid = (int)core.nextPid++;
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
    *entry = (*entry & SLOT_MASK) | ((uint32_t)frame << SLOT_BITS) | PRESENT;
    core.frames[frame] = (Frame){process, page};
    core.frameMap |= bit(frame);
    pushFrame(frame);
    return 1;
}

static int accessMemory(PCB *process, const Command *cmd, StepResult *out) //按照当前机器指令访存
{
    size_t page = cmd->address / PAGE_SIZE;
    size_t offset = cmd->address % PAGE_SIZE;
    uint8_t *cell;

    out->fault = (process->pages[page] & PRESENT) == 0;
    if (out->fault && !loadPage(process, page, out)) {
        return 0;
    }
    out->frame = (process->pages[page] >> SLOT_BITS) & FRAME_MASK;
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
    snapshot->frameMap = core.frameMap;
    snapshot->swapMap = core.swapMap;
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
            (entry & PRESENT) != 0,
            (uint8_t)((entry >> SLOT_BITS) & FRAME_MASK),
            (uint8_t)(entry & SLOT_MASK)
        };
    }
}

static void inspect(State *state) //获取系统状态以供输出
{
    state->tick = core.tick;
    state->frameMap = core.frameMap;
    state->swapMap = core.swapMap;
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

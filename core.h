#ifndef CORE_H
#define CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FIFO,
    LRU,
    CLOCK
} Policy;

/* 基础参数 */
enum {
    PAGE_BITS = 4,
    FRAME_BITS = 3,
    SLOT_BITS = 5,
    MAX_VIRTUAL_PAGES = 16,
    MAX_PROCESS_COUNT = 64,
    TIME_SLICE = 2,
    REPLACE_POLICY = FIFO //页面置换算法，可选FIFO、LRU、CLOCK
};

/* 派生参数。页表项从低到高依次存放对换槽号、页框号和存在位。 */
enum {
    PAGE_SIZE = 1u << PAGE_BITS,
    FRAME_COUNT = 1u << FRAME_BITS,
    SWAP_SLOT_COUNT = 1u << SLOT_BITS,
    MEMORY_SIZE = PAGE_SIZE * FRAME_COUNT,
    MAX_VIRTUAL_SIZE = PAGE_SIZE * MAX_VIRTUAL_PAGES,
    SWAP_SIZE = PAGE_SIZE * SWAP_SLOT_COUNT,
    OFFSET_MASK = PAGE_SIZE - 1,
    SLOT_MASK = SWAP_SLOT_COUNT - 1,
    FRAME_MASK = (FRAME_COUNT - 1u) << SLOT_BITS,
    PRESENT_MASK = 1u << (SLOT_BITS + FRAME_BITS),
    WORD_BITS = 64,
    FRAME_MAP_SIZE = (FRAME_COUNT - 1) / WORD_BITS + 1,
    SLOT_MAP_SIZE = (SWAP_SLOT_COUNT - 1) / WORD_BITS + 1,
    PID_MAP_SIZE = (MAX_PROCESS_COUNT - 1) / WORD_BITS + 1,
    MAX_LIVE_PROCESSES = MAX_PROCESS_COUNT < SWAP_SLOT_COUNT
                       ? (unsigned)MAX_PROCESS_COUNT : SWAP_SLOT_COUNT
};

static inline int testBit(const uint64_t *map, size_t index)
{
    return (int)((map[index / WORD_BITS] >> (index % WORD_BITS)) & 1u);
}

enum { INSTRUCTION_SIZE = 4 };

typedef struct Command {
    char op;
    size_t address;
    uint8_t value;
} Command;

typedef struct {
    size_t codeSize;
    size_t dataSize;
    uint8_t *code;
} Program;

typedef struct {
    void *context;
    /* Callbacks transfer PAGE_SIZE bytes and return nonzero on success. */
    int (*readPage)(void *context, size_t slot, uint8_t *page);
    int (*writePage)(void *context, size_t slot, const uint8_t *page);
} DiskIo;

typedef enum {
    CREATE_INVALID = -1,
    CREATE_FULL = -2,
    CREATE_MEMORY = -3,
    CREATE_IO = -4,
    CREATE_PID_FULL = -5
} CreateError;

typedef struct {
    int pid;
    size_t page;
} FrameInfo;

typedef struct {
    size_t address;
    size_t frame;
    int fault;
    FrameInfo victim; /* pid == 0 means no eviction. */
} AccessInfo;

typedef struct {
    size_t tick;
    uint64_t frameMap[FRAME_MAP_SIZE];
    uint64_t swapMap[SLOT_MAP_SIZE];
    FrameInfo frames[FRAME_COUNT];
    uint8_t memory[MEMORY_SIZE];
} Snapshot;

typedef struct {
    uint8_t present;
    uint32_t frame;
    uint32_t slot;
} PageState;

typedef struct {
    int pid;
    size_t pc;
    size_t pageCount;
    PageState pages[MAX_VIRTUAL_PAGES];
} ProcessState;

typedef struct {
    size_t tick;
    uint64_t frameMap[FRAME_MAP_SIZE];
    uint64_t swapMap[SLOT_MAP_SIZE];
    size_t processCount;
    ProcessState processes[MAX_LIVE_PROCESSES];
} State;

typedef enum {
    STEP_ADVANCE,
    STEP_STOP,
    STEP_INSPECT
} StepAction;

typedef enum {
    STEP_IDLE,
    STEP_DONE,
    STEP_IO,
    STEP_STOPPED,
    STEP_INSPECTED
} StepStatus;

typedef struct {
    size_t tick;
    int pid;
    size_t pc;
    char op;
    size_t address;
    uint8_t value;
    AccessInfo fetch;
    AccessInfo access;
    int sliceEnded;
    int finished;
    int hadProcesses; /* Used when stopping. */
    Snapshot snapshot; /* On inspect, or before reclaiming on finish or stop. */
    State state; /* On inspect, or before reclaiming on finish or stop. */
} StepResult;

int init(DiskIo disk);
int compileProgram(size_t dataSize, const Command *commands, size_t count, Program *program); //编译源程序，成功返回0，失败返回CreateError
void freeProgram(Program *program); //释放可执行程序占用的实机内存
int createProcess(const Program *program); //根据可执行程序创建进程，返回PID或CreateError
StepStatus step(StepAction action, StepResult *out);

#ifdef __cplusplus
}
#endif

#endif

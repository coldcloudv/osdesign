#ifndef CORE_H
#define CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PAGE_SIZE = 16,
    FRAME_COUNT = 8,
    MEMORY_SIZE = PAGE_SIZE * FRAME_COUNT,
    MAX_VIRTUAL_PAGES = 16,
    MAX_VIRTUAL_SIZE = PAGE_SIZE * MAX_VIRTUAL_PAGES,
    SWAP_SLOT_COUNT = 32,
    SWAP_SIZE = PAGE_SIZE * SWAP_SLOT_COUNT,
    TIME_SLICE = 2
};

typedef struct Command {
    char op;
    size_t address;
    uint8_t value;
    struct Command *next;
} Command;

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
    CREATE_IO = -4
} CreateError;

typedef struct {
    int pid;
    size_t page;
} FrameInfo;

typedef struct {
    size_t tick;
    uint32_t frameMap;
    uint32_t swapMap;
    FrameInfo frames[FRAME_COUNT];
    uint8_t memory[MEMORY_SIZE];
} Snapshot;

typedef struct {
    uint8_t present;
    uint8_t frame;
    uint8_t slot;
} PageState;

typedef struct {
    int pid;
    size_t pageCount;
    PageState pages[MAX_VIRTUAL_PAGES];
} ProcessState;

typedef struct {
    size_t tick;
    uint32_t frameMap;
    uint32_t swapMap;
    size_t processCount;
    ProcessState processes[SWAP_SLOT_COUNT];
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
    char op;
    size_t address;
    uint8_t value;
    size_t frame;
    int fault;
    FrameInfo victim; /* pid == 0 means no eviction. */
    int sliceEnded;
    int finished;
    int hadProcesses; /* Used when stopping. */
    Snapshot snapshot; /* On inspect, or before reclaiming on finish or stop. */
    State state; /* On inspect, or before reclaiming on finish or stop. */
} StepResult;

int init(DiskIo disk);
/* Copies count commands and returns a positive process ID or a CreateError. */
int createProcess(size_t virtualSize, const Command *commands, size_t count);
StepStatus step(StepAction action, StepResult *out);

#ifdef __cplusplus
}
#endif

#endif

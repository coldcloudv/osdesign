#ifndef STORAGE_HPP
#define STORAGE_HPP

#include "core.h"

#include <array>
#include <fstream>

struct SavedState {
    Snapshot core{};
    std::array<uint8_t, SWAP_SIZE> swap{};
};

class SwapFile {
public:
    bool open(const char *path);
    DiskIo io();
    bool capture(const Snapshot &snapshot, SavedState &state);

private:
    std::fstream file;
};

bool saveSnapshot(const char *path, const SavedState &state);
bool loadSnapshot(const char *path, SavedState &state);
void showSnapshot(std::ostream &out, const SavedState &state);
void showState(std::ostream &out, const State &state);
void showMemory(std::ostream &out, const Snapshot &snapshot);
void showSwap(std::ostream &out, const State &state, const std::array<uint8_t, SWAP_SIZE> &swap);

#endif

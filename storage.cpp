#include "storage.hpp"

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <sstream>
#include <string>

extern "C" {
static int readSwapPage(void *context, size_t slot, uint8_t *page)
{
    auto &file = *static_cast<std::fstream *>(context);
    file.clear();
    file.seekg(static_cast<std::streamoff>(slot * PAGE_SIZE));
    file.read(reinterpret_cast<char *>(page), PAGE_SIZE);
    return static_cast<bool>(file);
}

static int writeSwapPage(void *context, size_t slot, const uint8_t *page)
{
    auto &file = *static_cast<std::fstream *>(context);
    file.clear();
    file.seekp(static_cast<std::streamoff>(slot * PAGE_SIZE));
    file.write(reinterpret_cast<const char *>(page), PAGE_SIZE);
    file.flush();
    return static_cast<bool>(file);
}
}

bool SwapFile::open(const char *path)
{
    const std::array<char, SWAP_SIZE> zero{};
    file.open(path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    file.write(zero.data(), zero.size());
    file.flush();
    return static_cast<bool>(file);
}

DiskIo SwapFile::io()
{
    return {&file, readSwapPage, writeSwapPage};
}

bool SwapFile::capture(const Snapshot &snapshot, SavedState &state)
{
    file.clear();
    file.seekg(0);
    if (!file.read(reinterpret_cast<char *>(state.swap.data()), state.swap.size())) {
        return false;
    }
    state.core = snapshot;
    return true;
}

static void writeHex(std::ostream &out, const uint8_t *bytes, size_t count)
{
    constexpr char digits[] = "0123456789abcdef";
    for (size_t index = 0; index < count; ++index) {
        out << digits[bytes[index] >> 4] << digits[bytes[index] & 0xf];
    }
    out << '\n';
}

static bool readHex(std::istream &in, uint8_t *bytes, size_t count)
{
    std::string hex;
    if (!(in >> hex) || hex.size() != count * 2) {
        return false;
    }
    for (size_t index = 0; index < count; ++index) {
        unsigned value = 0;
        const char *start = hex.data() + index * 2;
        const auto parsed = std::from_chars(start, start + 2, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != start + 2) {
            return false;
        }
        bytes[index] = static_cast<uint8_t>(value);
    }
    return true;
}

static bool readMap(std::istream &in, uint64_t *map, size_t count)
{
    std::string token;
    for (size_t base = 0; base < count; base += WORD_BITS) {
        if (!(in >> token)) {
            return false;
        }
        uint64_t &word = map[base / WORD_BITS];
        const char *end = token.data() + token.size();
        const auto parsed = std::from_chars(token.data(), end, word);
        if (parsed.ec != std::errc{} || parsed.ptr != end) {
            return false;
        }
        const size_t remaining = count - base;
        if (remaining < WORD_BITS && (word >> remaining) != 0) {
            return false;
        }
    }
    return true;
}

bool saveSnapshot(const char *path, const SavedState &state)
{
    const auto &snapshot = state.core;
    std::ofstream out(path);
    out << "OSVM1 " << PAGE_SIZE << ' ' << FRAME_COUNT << ' ' << SWAP_SLOT_COUNT << '\n'
        << snapshot.tick;
    for (uint64_t word : snapshot.frameMap) {
        out << ' ' << word;
    }
    for (uint64_t word : snapshot.swapMap) {
        out << ' ' << word;
    }
    out << '\n';
    for (const auto &frame : snapshot.frames) {
        out << frame.pid << ' ' << frame.page << '\n';
    }
    writeHex(out, snapshot.memory, MEMORY_SIZE);
    writeHex(out, state.swap.data(), state.swap.size());
    out.close();
    return static_cast<bool>(out);
}

bool loadSnapshot(const char *path, SavedState &state)
{
    std::ifstream in(path);
    SavedState loaded;
    auto &snapshot = loaded.core;
    std::string tag;
    size_t pageSize, frameCount, slotCount;

    if (!(in >> tag >> pageSize >> frameCount >> slotCount) ||
        tag != "OSVM1" || pageSize != PAGE_SIZE || frameCount != FRAME_COUNT ||
        slotCount != SWAP_SLOT_COUNT ||
        !(in >> snapshot.tick) || !readMap(in, snapshot.frameMap, FRAME_COUNT) ||
        !readMap(in, snapshot.swapMap, SWAP_SLOT_COUNT)) {
        return false;
    }
    for (size_t index = 0; index < FRAME_COUNT; ++index) {
        auto &frame = snapshot.frames[index];
        const bool used = testBit(snapshot.frameMap, index);
        if (!(in >> frame.pid >> frame.page) ||
            (used && (frame.pid <= 0 || frame.page >= MAX_VIRTUAL_PAGES)) ||
            (!used && (frame.pid != 0 || frame.page != 0))) {
            return false;
        }
    }
    if (!readHex(in, snapshot.memory, MEMORY_SIZE) ||
        !readHex(in, loaded.swap.data(), loaded.swap.size())) {
        return false;
    }
    in >> std::ws;
    if (!in.eof()) {
        return false;
    }
    state = loaded;
    return true;
}

static void showMap(std::ostream &out, const uint64_t *map, size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        out << testBit(map, index);
    }
    out << '\n';
}

void showState(std::ostream &out, const State &state)
{
    out << "Tick " << state.tick << '\n';
    out << "Physical bitmap [0.." << FRAME_COUNT - 1 << "] ";
    showMap(out, state.frameMap, FRAME_COUNT);
    out << "Swap bitmap     [0.." << SWAP_SLOT_COUNT - 1 << "] ";
    showMap(out, state.swapMap, SWAP_SLOT_COUNT);

    if (state.processCount == 0) {
        out << "No active processes.\n";
    }
    for (size_t index = 0; index < state.processCount; ++index) {
        const auto &process = state.processes[index];
        out << "P" << process.pid << " PC=" << process.pc << " page table\n";
        out << "Page  Present  Frame  Swap slot\n";
        for (size_t page = 0; page < process.pageCount; ++page) {
            const auto &entry = process.pages[page];
            out << std::setw(4) << page << "  " << std::setw(7)
                << static_cast<unsigned>(entry.present) << "  " << std::setw(5);
            if (entry.present) {
                out << static_cast<unsigned>(entry.frame);
            } else {
                out << '-';
            }
            out << "  " << std::setw(9) << static_cast<unsigned>(entry.slot) << '\n';
        }
    }
}

static void showPages(std::ostream &out, const char *label, size_t tick,
                      const FrameInfo *owners, const uint8_t *data, size_t count)
{
    constexpr char digits[] = "0123456789ABCDEF";
    const int width = std::max(2, (PAGE_BITS + 3) / 4);
    std::ostringstream offsets;
    offsets << std::hex << std::uppercase << std::setfill('0');
    for (size_t offset = 0; offset < PAGE_SIZE; ++offset) {
        offsets << ' ' << std::setw(width) << offset;
    }
    out << "Tick " << tick << '\n' << std::setw(5) << label << "  PID  Page " << offsets.str() << '\n';
    for (size_t index = 0; index < count; ++index) {
        const auto &owner = owners[index];
        out << std::setw(5) << index << "  ";
        if (owner.pid == 0) {
            out << "Free      ";
        } else {
            out << std::setw(3) << owner.pid << "  " << std::setw(4) << owner.page << ' ';
        }
        for (size_t offset = 0; offset < PAGE_SIZE; ++offset) {
            uint8_t value = data[index * PAGE_SIZE + offset];
            out << std::setw(width) << digits[value >> 4] << digits[value & 15];
        }
        out << '\n';
    }
}

void showMemory(std::ostream &out, const Snapshot &snapshot)
{
    showPages(out, "Frame", snapshot.tick, snapshot.frames, snapshot.memory, FRAME_COUNT);
}

void showSwap(std::ostream &out, const State &state, const std::array<uint8_t, SWAP_SIZE> &swap)
{
    FrameInfo owners[SWAP_SLOT_COUNT]{};
    for (size_t index = 0; index < state.processCount; ++index) {
        const auto &process = state.processes[index];
        for (size_t page = 0; page < process.pageCount; ++page) {
            owners[process.pages[page].slot] = {process.pid, page};
        }
    }
    showPages(out, "Slot", state.tick, owners, swap.data(), SWAP_SLOT_COUNT);
}

void showSnapshot(std::ostream &out, const SavedState &state)
{
    const auto &snapshot = state.core;
    out << "Snapshot tick " << snapshot.tick << '\n';
    out << "Physical bitmap ";
    showMap(out, snapshot.frameMap, FRAME_COUNT);
    out << "Swap bitmap     ";
    showMap(out, snapshot.swapMap, SWAP_SLOT_COUNT);
    for (size_t index = 0; index < FRAME_COUNT; ++index) {
        const auto &frame = snapshot.frames[index];
        if (frame.pid != 0) {
            out << "Frame " << index << " P" << frame.pid << " page " << frame.page << "  ";
            writeHex(out, snapshot.memory + index * PAGE_SIZE, PAGE_SIZE);
        }
    }
    for (size_t slot = 0; slot < SWAP_SLOT_COUNT; ++slot) {
        if (testBit(snapshot.swapMap, slot)) {
            out << "Slot " << slot << "  ";
            writeHex(out, state.swap.data() + slot * PAGE_SIZE, PAGE_SIZE);
        }
    }
}

#include "storage.hpp"

#include <charconv>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

static constexpr char SWAP_PATH[] = "vm-swap.bin";
static constexpr char SNAPSHOT_PATH[] = "vm-snapshot.txt";

static bool readNumber(std::istream &in, size_t &value)
{
    std::string token;
    if (!(in >> token)) {
        return false;
    }
    const char *end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

static void submit(std::istream &in)
{
    size_t dataSize;
    std::string op;
    std::vector<Command> commands;

    if (!readNumber(in, dataSize)) {
        std::cout << "Usage: C <data bytes> [R offset | W offset value] ... H\n";
        return;
    }
    while (in >> op) {
        Command cmd{};
        size_t value = 0;
        if (op != "H" && ((op != "R" && op != "W") || !readNumber(in, cmd.address) ||
                          (op == "W" && (!readNumber(in, value) || value > UINT8_MAX)))) {
            std::cout << "Invalid command. Use R <offset>, W <offset> <0..255>, or H.\n";
            return;
        }
        cmd.op = op.front();
        cmd.value = static_cast<uint8_t>(value);
        commands.push_back(cmd);
    }

    Program program{};
    const int status = compileProgram(dataSize, commands.data(), commands.size(), &program);
    if (status == CREATE_INVALID) {
        std::cout << "Use exactly one H at the end. Offsets must be within the data area.\n"
                  << "Code (" << INSTRUCTION_SIZE << " bytes per instruction including H) and data "
                  << "must fit in " << MAX_VIRTUAL_SIZE << " bytes.\n";
        return;
    }
    if (status != 0) {
        std::cerr << "Unable to allocate the program.\n";
        return;
    }
    const int pid = createProcess(&program);
    freeProgram(&program);
    switch (pid) {
    case CREATE_INVALID:
        std::cout << "Invalid executable program.\n";
        break;
    case CREATE_FULL:
        std::cout << "Insufficient free swap slots.\n";
        break;
    case CREATE_PID_FULL:
        std::cout << "No free process IDs.\n";
        break;
    case CREATE_MEMORY:
        std::cerr << "Unable to allocate the process.\n";
        break;
    case CREATE_IO:
        std::cerr << "Unable to initialize the process's swap pages.\n";
        break;
    default:
        std::cout << "Created P" << pid << '\n';
        break;
    }
}

static void showAccess(const AccessInfo &access) //输出一次访存的地址转换、缺页及页面置换信息
{
    std::cout << "VA " << access.address << " (page " << (access.address >> PAGE_BITS)
              << ") -> frame " << access.frame << ", PA "
              << access.frame * PAGE_SIZE + (access.address & OFFSET_MASK);
    if (access.fault) {
        std::cout << "  page fault";
    }
    if (access.victim.pid != 0) {
        std::cout << "  evicted P" << access.victim.pid << " page " << access.victim.page;
    }
    std::cout << '\n';
}

static void showStep(const StepResult &result)
{
    std::cout << "[" << result.tick << "] P" << result.pid << " PC=" << result.pc << ' ' << result.op;
    if (result.op != 'H') {
        std::cout << ' ' << result.address << " = " << static_cast<unsigned>(result.value);
    }
    if (result.finished) {
        std::cout << "  finished";
    } else if (result.sliceEnded) {
        std::cout << "  slice complete";
    }
    std::cout << "\n  Fetch  ";
    showAccess(result.fetch);
    if (result.op != 'H') {
        std::cout << "  Data   ";
        showAccess(result.access);
    }
}

static void showLiveState(const char *action)
{
    StepResult result;
    step(STEP_INSPECT, &result);
    std::cout << "State after " << action << '\n';
    showState(std::cout, result.state);
}

static int run()
{
    SwapFile disk;
    SavedState lastState;
    bool saved = false;
    std::string line;

    if (!disk.open(SWAP_PATH) || !init(disk.io())) {
        std::cerr << "Unable to initialize " << SWAP_PATH << '\n';
        return 1;
    }
    std::cout << "S  step | C <data bytes> [R offset | W offset value] ... H | E  end\n"
              << "M  physical memory | D  swap contents\n";
    std::cout << "Bitmaps: 0 = free, 1 = occupied.\n";
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string action, extra;
        if (!(in >> action)) {
            continue;
        }
        if (action == "C") {
            submit(in);
            showLiveState("C");
            continue;
        }
        if ((action != "S" && action != "E" && action != "M" && action != "D") || (in >> extra)) {
            std::cout << "Expected S, C <data bytes> [commands] H, M, D, or E.\n";
            continue;
        }
        if (action == "E") {
            break;
        }

        StepResult result;
        if (action == "M" || action == "D") {
            step(STEP_INSPECT, &result);
            if (action == "M") {
                showMemory(std::cout, result.snapshot);
            } else {
                SavedState live;
                if (disk.capture(result.snapshot, live)) {
                    showSwap(std::cout, result.state, live.swap);
                } else {
                    std::cerr << "Unable to read the swap file.\n";
                }
            }
            continue;
        }
        const auto status = step(STEP_ADVANCE, &result);
        if (status == STEP_IDLE) {
            std::cout << "CPU idle.\n";
        } else if (status == STEP_IO) {
            std::cerr << "Swap I/O failed for P" << result.pid << ". S retries the command.\n";
        } else {
            showStep(result);
            if (result.finished) {
                std::cout << "State before reclaiming P" << result.pid << '\n';
                showState(std::cout, result.state);
                saved = disk.capture(result.snapshot, lastState);
                if (!saved) {
                    std::cerr << "Unable to capture the finished process.\n";
                }
            }
        }
        showLiveState("S");
    }

    StepResult result;
    step(STEP_STOP, &result);
    if (result.hadProcesses) {
        std::cout << "State before stop cleanup\n";
        showState(std::cout, result.state);
    }
    showLiveState("E");
    if (result.hadProcesses || !saved) {
        saved = disk.capture(result.snapshot, lastState);
    }
    if (!saved || !saveSnapshot(SNAPSHOT_PATH, lastState)) {
        std::cerr << "Unable to save " << SNAPSHOT_PATH << '\n';
        return 1;
    }
    std::cout << "Saved " << SNAPSHOT_PATH << " at tick " << lastState.core.tick << '\n';
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1) {
        return run();
    }
    if (std::string_view(argv[1]) == "--load" && argc <= 3) {
        const char *path = argc == 3 ? argv[2] : SNAPSHOT_PATH;
        SavedState state;
        if (!loadSnapshot(path, state)) {
            std::cerr << "Unable to read a compatible snapshot from " << path << '\n';
            return 1;
        }
        showSnapshot(std::cout, state);
        return 0;
    }
    std::cerr << "Usage: vm [--load [snapshot path]]\n";
    return 1;
}

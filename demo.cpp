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
    size_t virtualSize;
    std::string op;
    std::vector<Command> commands;

    if (!readNumber(in, virtualSize)) {
        std::cout << "Usage: C <virtual bytes> <R address | W address value> ...\n";
        return;
    }
    while (in >> op) {
        Command cmd{};
        size_t value = 0;
        if ((op != "R" && op != "W") || !readNumber(in, cmd.address) ||
            (op == "W" && (!readNumber(in, value) || value > UINT8_MAX))) {
            std::cout << "Invalid command. Use R <address> or W <address> <0..255>.\n";
            return;
        }
        cmd.op = op.front();
        cmd.value = static_cast<uint8_t>(value);
        commands.push_back(cmd);
    }

    const int pid = createProcess(virtualSize, commands.data(), commands.size());
    switch (pid) {
    case CREATE_INVALID:
        std::cout << "Invalid process size, empty script, or address outside the process.\n";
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

static void showStep(const StepResult &result)
{
    std::cout << "[" << result.tick << "] P" << result.pid << ' ' << result.op << ' '
              << result.address << " = " << static_cast<unsigned>(result.value)
              << "  frame " << result.frame;
    if (result.fault) {
        std::cout << "  page fault";
    }
    if (result.victim.pid != 0) {
        std::cout << "  evicted P" << result.victim.pid << " page " << result.victim.page;
    }
    if (result.finished) {
        std::cout << "  finished";
    } else if (result.sliceEnded) {
        std::cout << "  slice complete";
    }
    std::cout << '\n';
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
    std::cout << "S  step | C <virtual bytes> <R address | W address value> ... | E  end\n"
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
            std::cout << "Expected S, C <virtual bytes> <commands>, M, D, or E.\n";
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

// Stands for the ulsp of a release in the update suites: a program that starts on every
// system they run on. What it does with `--version` is said in its environment.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <string>
#include <string_view>

int main(int argc, char** argv) {
    const char* told = std::getenv("ULSP_STUB"); // NOLINT(concurrency-mt-unsafe)
    if (argc != 2 || std::string_view(argv[1]) != "--version" || told == nullptr) {
        return 2;
    }
    const std::string_view act = told;
    if (act == "exit 132") {
        std::fputs("Illegal instruction\n", stderr);
        return 132;
    }
    if (act == "silent") {
        return 0;
    }
    if (act == "hang") {
        // Killed long before; should that fail, it does not stay on the machine either.
        std::promise<void> never;
        never.get_future().wait_for(std::chrono::minutes{2});
        return 0;
    }
    if (act == "ask") { // what a prompt would do: nobody answers it
        while (std::getchar() != EOF) {
        }
        std::puts("0.0.2");
        return 0;
    }
    std::puts(told);
    return 0;
}

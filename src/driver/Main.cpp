#include "driver/Command.h"
#include <iostream>
#include <vector>

int main(int argc, char **argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    return huc::driver::run(args, std::cout, std::cerr);
}

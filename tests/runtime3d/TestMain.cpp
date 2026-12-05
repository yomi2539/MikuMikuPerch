#include "Test.hpp"
#include <iostream>
int main(int argc, char **argv)
{
    int failed = 0, ran = 0;
    for (const auto &c : mmp::tests::Cases())
    {
        if (argc > 1 && c.name.find(argv[1]) == std::string::npos)
            continue;
        ++ran;
        try
        {
            c.run();
            std::cout << "PASS " << c.name << '\n';
        }
        catch (const std::exception &e)
        {
            ++failed;
            std::cerr << "FAIL " << c.name << ": " << e.what() << '\n';
        }
    }
    std::cout << ran << " tests, " << failed << " failures\n";
    return !ran || failed;
}

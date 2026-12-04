#pragma once

#include <string>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace nx::posix
{
    // Runs a program by its name, with its arguments, and doesn't wait for it: started by a child that goes at once, so
    // that the one that runs belongs to nobody and nothing is left waiting to be reaped. In a session of its own, so a
    // terminal's Ctrl+C doesn't reach it. False if it couldn't be started.
    inline bool runAway(const std::vector<std::string>& words)
    {
        if (words.empty())
        {
            return false;
        }
        // Made before forking: a child of a program with threads may only make the calls it needs.
        std::vector<char*> argv;
        for (const std::string& w : words)
        {
            argv.push_back(const_cast<char*>(w.c_str()));
        }
        argv.push_back(nullptr);
        const pid_t first = fork();
        if (first < 0)
        {
            return false;
        }
        if (first == 0)
        {
            if (fork() == 0)
            {
                setsid();
                execvp(argv[0], argv.data());
            }
            _exit(0);
        }
        int status = 0;
        waitpid(first, &status, 0);
        return true;
    }
}

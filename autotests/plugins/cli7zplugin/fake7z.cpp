/*
    SPDX-FileCopyrightText: 2026 Méven Car <meven@kde.org>

    SPDX-License-Identifier: BSD-2-Clause
*/

#include <cstdio>
#include <cstring>

// Stands in for 7z in cli7ztest, and erases the progress like 7-Zip on Windows.
int main(int argc, char **argv)
{
    std::puts("7-Zip 26.06");
    if (argc > 1 && std::strcmp(argv[1], "x") == 0) {
        std::fputs("  0%\r    \r 21% 1 - f\r          \r 48% 1 - f\r          \r", stderr);
        std::puts("Everything is Ok");
    }
    return 0;
}

#ifndef XBUFFER_CSHARP_TESTS_COMMITTED_HPP
#define XBUFFER_CSHARP_TESTS_COMMITTED_HPP

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace committed {
    inline std::string read(const char* path) {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    // Whether generate(path) writes what the committed file holds: 0, or 1 and
    // the first line that differs.
    inline int compare(const char* file, int (*generate)(const char*)) {
        const std::string written = std::string(file).substr(std::string(file).find_last_of("/\\") + 1) + ".now";
        const int failed = generate(written.c_str());
        const std::string now = read(written.c_str()), before = read(file);
        std::remove(written.c_str());
        if (failed == 0 && now == before && !now.empty()) return 0;
        std::size_t line = 1, at = 0;
        while (at < now.size() && at < before.size() && now[at] == before[at]) line += now[at++] == '\n';
        const auto rest = [&](const std::string& text) {
            const std::size_t start = at == 0 ? 0 : text.rfind('\n', at - 1) + 1;
            return text.substr(start, text.find('\n', at) - start);
        };
        std::printf("%s differs from what this compiler writes, line %zu:\n  file: %s\n  now:  %s\n",
                    file, line, rest(before).c_str(), rest(now).c_str());
        return 1;
    }
}

#endif

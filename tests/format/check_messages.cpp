// Checks a file of messages, one behind the other, with checker.hpp and prints their contents.
//
//   check_messages TYPE FILE            compact messages, as the untrusted link checks them
//   check_messages TYPE FILE image      images of a type that is not marked for players
//   check_messages TYPE FILE marked     images of a marked type
//
// TYPE is a type as checker.hpp describes it, for example 'game.Unit {id u64, name string}'.
#include "checker.hpp"

#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>

namespace {

int check(const checker::Message& message, const std::string& bytes, const std::string& form) {
    const checker::u64 type = checker::fingerprint(message);
    std::printf("%s: fingerprint 0x%016llx\n", message.name.c_str(), static_cast<unsigned long long>(type));
    int bad = 0;
    for (std::size_t at = 0, count = 0; at != bytes.size(); ++count) {
        checker::u64 used = bytes.size() - at;
        if (used >= checker::HEADER) {
            const auto announced = checker::read(reinterpret_cast<const unsigned char*>(bytes.data()) + at + 4, 4);
            used = announced < checker::HEADER ? used : std::min(used, announced);
        }
        const std::string_view one(bytes.data() + at, static_cast<std::size_t>(used));
        std::vector<std::string> faults;
        checker::Value content;
        if (form.empty()) {
            const checker::Result result = checker::check_compact(message, type, one);
            if (result.verdict != checker::Verdict::ok) {
                faults.push_back(std::string(name_of(result.verdict)) + ": " + result.reason);
            }
            content = result.content;
        } else {
            checker::Image image = checker::check_image(message, type, one, form == "marked");
            faults = std::move(image.faults);
            content = std::move(image.content);
        }
        std::printf("message %zu at %zu, %zu bytes: ", count, at, one.size());
        std::printf("%s\n", faults.empty() ? dump(*message.root, content).c_str() : "BAD");
        for (const std::string& fault : faults) {
            std::printf("  %s\n", fault.c_str());
        }
        bad += !faults.empty();
        at += one.size();
    }
    return bad == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string form = argc == 4 ? argv[3] : "";
    if (argc < 3 || argc > 4 || (argc == 4 && form != "image" && form != "marked")) {
        std::fprintf(stderr, "usage: %s TYPE FILE [image | marked]\n", argv[0]);
        return 2;
    }
    std::ifstream file(argv[2], std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "cannot read %s\n", argv[2]);
        return 2;
    }
    const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    try {
        return check(checker::parse(argv[1]), bytes, form);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 2;
    }
}

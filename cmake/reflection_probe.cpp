// Built at configure time: has this toolchain C++26 reflection (XBufferTargets.cmake)?
#include <meta>

struct Probe {
    int value = 7;
};

int main() {
    int sum = 0;
    template for (constexpr auto member : std::define_static_array(std::meta::nonstatic_data_members_of(
                      ^^Probe, std::meta::access_context::unchecked()))) {
        sum += Probe{}.[:member:];
    }
    return sum == 7 ? 0 : 1;
}

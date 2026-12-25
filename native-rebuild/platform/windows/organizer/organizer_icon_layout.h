#pragma once

#include <set>
#include <string>

namespace lume::platform::windows {
// Changes Explorer's icon coordinates only. Saved coordinates are recovered
// when a box is closed, on exit, or after an interrupted session.
class OrganizerIconLayout final {
public:
    explicit OrganizerIconLayout(std::string journal);
    bool Apply(const std::set<std::string>& collected, std::size_t* matched = nullptr);
    bool Restore() { return Apply({}); }
private:
    std::string journal_;
};
}

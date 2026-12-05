#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct Polymorphic {
    virtual ~Polymorphic() = default;
    virtual int value() const = 0;
};
struct Concrete final : Polymorphic {
    int value() const override { return 42; }
};

int main() {
    std::vector<int> values{7, 2, 5, 1};
    std::sort(values.begin(), values.end());
    std::map<int, std::string> names;
    names.emplace(1, "proshivkaOS");
    std::unique_ptr<Polymorphic> object(new Concrete);
    Polymorphic *base = object.get();
    Concrete *derived = dynamic_cast<Concrete *>(base);
    try {
        if (!derived || derived->value() != 42 || values.front() != 1)
            throw values.front();
        if (names.at(1).size() != 11)
            throw 2;
    } catch (...) {
        return 1;
    }
    return 0;
}

#include "modules/misc/CommandText.hpp"
#include <cassert>

int main() {
    using bettertools::commands::normalize;
    assert(normalize("  say hello, world\t") == "/say hello, world");
    assert(normalize("/help") == "/help");
    assert(normalize(" / ").empty());
    assert(normalize("say test\n/help").empty());
    assert(normalize(std::string("say\0hello", 9)).empty());
    assert(normalize(std::string(1024, 'a')).empty());
    assert(normalize('/' + std::string(1023, 'a')).size() == 1024);
}

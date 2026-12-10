#include "core/Runtime.hpp"
#include <pl/Mod.hpp>

class BetterToolsMod {
public:
    static BetterToolsMod& instance() {
        static BetterToolsMod mod;
        return mod;
    }

    bool load(pl::mod::ModContext& context) { return bettertools::core::Runtime::get().load(context); }
    bool enable(pl::mod::ModContext& context) { return bettertools::core::Runtime::get().enable(context); }
    bool disable(pl::mod::ModContext& context) { return bettertools::core::Runtime::get().disable(context); }
    bool unload(pl::mod::ModContext& context) { return bettertools::core::Runtime::get().unload(context); }
};

PL_REGISTER_MOD(BetterToolsMod, BetterToolsMod::instance())

#pragma once
#include <functional>
#include <mutex>
#include <sol/sol.hpp>

namespace sol {
class state_view;
}

namespace rgui {

/// Provide a default implementation ofr the bindLua callbackExecute, which syncronously execute le lua function with args.
extern void callbackExecuteDefault(sol::main_function& callback, std::vector<sol::object>& args);

/// Registers the script-facing rgui API in an embedding application's Lua state.
/// The caller owns the state, its allocator, libraries, and script execution policy.
/// Every Lua interaction with an rgui object is serialized through mutex.
/// bindTree also registers rgui.UiTree and rgui.tree(), whose draw() runs Dear ImGui on the
/// calling thread. Pass false when scripts run on another thread than the one that draws,
/// or are not trusted: the embedding then owns each UiTree and takes its root from a script.
/// callbackExecute receives each callback anchored to the state's main thread, whatever
/// coroutine registered it, and its node argument as an owning pointer.
extern void bindLua(sol::state_view state, std::recursive_mutex& mutex,
                    std::function<void(sol::main_function&, std::vector<sol::object>&)> callbackExecute,
                    bool bindTree = true);

} // namespace rgui

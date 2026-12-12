#pragma once

#include "../Module.hpp"
#include "commentkey_logic.hpp"

#include <array>
#include <cstddef>
#include <functional>
#include <deque>
#include <mutex>
#include <string>

// Text is queued by input callbacks and transmitted on the client-update thread.
class CommentKeyModule final : public Module {
public:
    using Sender = std::function<void(const std::string&)>;
    explicit CommentKeyModule(Sender sender = {});
    ~CommentKeyModule() override;

    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void onClientUpdate() override;
    bool onKeyEvent(int key, bool down) override;
    void loadConfig(const nlohmann::json& config) override;
    void saveConfig(nlohmann::json& config) override;
    void setSender(Sender sender);

private:
    void sendButton(std::size_t index);
    void syncButtons();
    void unregisterButtons();

    std::mutex mMutex;
    bettertools::commentkey::InputPolicy mInput;
    Sender mSender;
    std::deque<std::string> mPending;
};

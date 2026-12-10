#pragma once

#include "../Module.hpp"
#include <jni.h>
#include <mutex>

class HitSoundModule final : public Module {
public:
    HitSoundModule();
    static void setJavaVm(JavaVM* vm);
    void onInit() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

private:
    void prepare();
    void play();
    void release();
    std::mutex m_mutex;
    std::string m_file;
    float m_volume = 0.65f;
    bool m_dirty = true;
    jobject m_audio = nullptr;
    jmethodID m_play = nullptr;
    jmethodID m_release = nullptr;
    jint m_sound = 0;
};

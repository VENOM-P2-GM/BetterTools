#include "hitsound.hpp"
#include "config/ConfigManager.hpp"
#include "core/HitFeedback.hpp"
#include <bettertools/events/EventBus.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cctype>
#include <filesystem>

namespace {
std::atomic<JavaVM*> vm{nullptr};
HitSoundModule* module = nullptr;

struct Env {
    JavaVM* owner = vm.load();
    JNIEnv* env = nullptr;
    bool attached = false;
    Env() {
        if (!owner) return;
        const auto status = owner->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (status == JNI_EDETACHED) {
#ifdef __ANDROID__
            attached = owner->AttachCurrentThread(&env, nullptr) == JNI_OK;
#else
            attached = owner->AttachCurrentThread(reinterpret_cast<void**>(&env), nullptr) == JNI_OK;
#endif
            if (!attached) env = nullptr;
        } else if (status != JNI_OK) env = nullptr;
    }
    ~Env() { if (attached) owner->DetachCurrentThread(); }
};

bool clearException(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

std::filesystem::path soundPath(const std::string& name) {
    const std::filesystem::path file(name);
    const auto config = bettertools::config::ConfigManager::get().getConfigPath();
    if (config.empty() || name.find('\0') != std::string::npos || file != file.filename() || name == "." || name == "..") return {};
    auto dir = std::filesystem::path(config).parent_path() / "hitsounds";
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    if (error || name.empty()) return {};
    auto extension = file.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (extension != ".wav" && extension != ".ogg" && extension != ".mp3" && extension != ".m4a" && extension != ".flac") return {};
    const auto path = dir / file;
    const auto status = std::filesystem::symlink_status(path, error);
    return !error && std::filesystem::is_regular_file(status) ? path : std::filesystem::path{};
}
}

HitSoundModule::HitSoundModule() : Module("Hit Sound", "Play a local sound when a melee target takes damage. Leave Sound File empty for the built-in tone.") {
    hideInHudEditor = true;
    module = this;
}

void HitSoundModule::setJavaVm(JavaVM* value) { vm.store(value); }

void HitSoundModule::onInit() {
    bettertools::events::bus().subscribe<bettertools::events::LocalPlayerTickEvent>([this](auto&) { if (enabled) prepare(); });
    bettertools::core::hitfeedback::subscribe([](auto*) { module->play(); }, [] { return module && module->enabled; });
}

void HitSoundModule::prepare() {
    std::lock_guard lock(m_mutex);
    if (!m_dirty) return;
    Env guard;
    auto* env = guard.env;
    if (!env) return;
    m_dirty = false;
    release();
    const auto path = soundPath(m_file);
    if (!m_file.empty() && path.empty()) return;
    const bool custom = !path.empty();
    const auto klass = env->FindClass(custom ? "android/media/SoundPool" : "android/media/ToneGenerator");
    if (clearException(env) || !klass) return;
    const auto ctor = env->GetMethodID(klass, "<init>", custom ? "(III)V" : "(II)V");
    if (clearException(env) || !ctor) { env->DeleteLocalRef(klass); return; }
    const auto playMethod = env->GetMethodID(klass, custom ? "play" : "startTone", custom ? "(IFFIIF)I" : "(II)Z");
    if (clearException(env) || !playMethod) { env->DeleteLocalRef(klass); return; }
    const auto releaseMethod = env->GetMethodID(klass, "release", "()V");
    if (clearException(env) || !releaseMethod) { env->DeleteLocalRef(klass); return; }
    // Android STREAM_MUSIC is 3. SoundPool decodes the selected clip asynchronously.
    auto local = custom ? env->NewObject(klass, ctor, 2, 3, 0)
                        : env->NewObject(klass, ctor, 3, static_cast<int>(m_volume * 100));
    if (clearException(env) || !local) { env->DeleteLocalRef(klass); return; }
    jint sound = 0;
    if (custom) {
        const auto load = env->GetMethodID(klass, "load", "(Ljava/lang/String;I)I");
        if (!clearException(env) && load) {
            const auto filename = env->NewStringUTF(path.string().c_str());
            if (!clearException(env) && filename) {
                sound = env->CallIntMethod(local, load, filename, 1);
                if (clearException(env)) sound = 0;
                env->DeleteLocalRef(filename);
            }
        }
    }
    if (!custom || sound > 0) {
        m_audio = env->NewGlobalRef(local);
        clearException(env);
    }
    if (m_audio) { m_sound = sound; m_play = playMethod; m_release = releaseMethod; }
    else { env->CallVoidMethod(local, releaseMethod); clearException(env); }
    env->DeleteLocalRef(local);
    env->DeleteLocalRef(klass);
}

void HitSoundModule::play() {
    std::lock_guard lock(m_mutex);
    if (!m_audio || m_dirty || m_volume == 0) return;
    Env guard;
    if (!guard.env) return;
    if (m_sound) guard.env->CallIntMethod(m_audio, m_play, m_sound, m_volume, m_volume, 1, 0, 1.0f);
    else guard.env->CallBooleanMethod(m_audio, m_play, 25, 55); // TONE_PROP_BEEP
    clearException(guard.env);
}

void HitSoundModule::release() {
    if (!m_audio) return;
    Env guard;
    if (!guard.env) return;
    guard.env->CallVoidMethod(m_audio, m_release);
    clearException(guard.env);
    guard.env->DeleteGlobalRef(m_audio);
    m_audio = nullptr;
    m_sound = 0;
}

void HitSoundModule::onDisable() { std::lock_guard lock(m_mutex); release(); m_dirty = true; }

void HitSoundModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_mutex);
    const auto file = j.value("soundFile", m_file);
    const float volume = j.value("volume", m_volume);
    if (file != m_file || (std::isfinite(volume) && volume != m_volume)) m_dirty = true;
    m_file = file;
    if (std::isfinite(volume)) m_volume = std::clamp(volume, 0.0f, 1.0f);
}

void HitSoundModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    std::lock_guard lock(m_mutex);
    j["soundFile"] = m_file;
    j["volume"] = m_volume;
}

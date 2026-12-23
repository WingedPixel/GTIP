#pragma once
#include <atomic>
#include <cstdint>

namespace gtip {

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    bool init();
    void shutdown();

    // Real-time continuous synthesis parameters
    void setEngineState(bool active, float rpmNorm, bool isBoat, float speedNorm);
    void setSirenState(bool active, float proximity01);
    void setOceanState(float proximity01);
    void setWeatherState(float rainIntensity01);

    // One-shot sound triggers
    void playGunshot(int weaponType); // 0=pistol, 1=rifle, 2=shotgun
    void playImpact(float intensity = 1.0f);
    void playExplosion();
    void playTireScreech(float intensity);
    void playThunder(float intensity = 1.0f);

private:
    struct Impl;
    Impl* m_impl = nullptr;
};

} // namespace gtip

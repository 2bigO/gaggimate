// Native Unity unit tests for StilosaThermalController.
// Run: pio test -e native -f test_stilosa_thermal

#include <unity.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

#include "peripherals/StilosaThermalController.h"

namespace {

// Synthetic DeLonghi Stilosa coupled thermal plant in RAW sensor °C (T_amb = 22 °C)
struct SyntheticStilosaPlant {
    float k_p = 0.973f;
    float tau_h = 21.66f;
    float tau_s = 29.63f;
    float a_bg = 0.0022f;
    float a_gb = 0.0045f;
    float a_ba = 0.00025f;
    float t_amb = 22.0f;
    size_t dead_time_s = 0;

    float q = 0.0f;
    float tb = 22.0f;
    float tg = 22.0f;
    float ts = 22.0f;
    std::deque<float> u_delay;

    void init(float t0, float tg0, float initU = 0.0f) {
        q = initU;
        tb = t0;
        tg = tg0;
        ts = t0;
        u_delay.assign(dead_time_s, initU);
    }

    void step1s(float uCmd, float flowMlPerSec = 0.0f) {
        const float uIn = std::clamp(uCmd, 0.0f, 1.0f);
        float u = uIn;
        if (dead_time_s > 0) {
            u_delay.push_back(uIn);
            u = u_delay.front();
            u_delay.pop_front();
        }
        const float flowK = flowMlPerSec > 0.01f ? (flowMlPerSec * 4.184f / 1135.0f) : 0.0f;
        constexpr int N = 10;
        constexpr float H = 0.1f;
        for (int i = 0; i < N; ++i) {
            const float dq1 = (u - q) / tau_h;
            const float db1 = k_p * q - a_bg * (tb - tg) - a_ba * (tb - t_amb) - flowK * std::max(0.0f, tb - 20.0f);
            const float dg1 = a_gb * (tb - tg);
            const float ds1 = (tb - ts) / tau_s;

            const float qm = q + H * dq1;
            const float bm = tb + H * db1;
            const float gm = tg + H * dg1;
            const float sm = ts + H * ds1;

            const float dq2 = (u - qm) / tau_h;
            const float db2 = k_p * qm - a_bg * (bm - gm) - a_ba * (bm - t_amb) - flowK * std::max(0.0f, bm - 20.0f);
            const float dg2 = a_gb * (bm - gm);
            const float ds2 = (bm - sm) / tau_s;

            q += 0.5f * H * (dq1 + dq2);
            tb += 0.5f * H * (db1 + db2);
            tg += 0.5f * H * (dg1 + dg2);
            ts += 0.5f * H * (ds1 + ds2);
        }
    }
};

struct RunMetrics {
    float peakSensor = 0.0f;
    float finalSensor = 0.0f;
    int settle1s = -1;
};

RunMetrics runClosedLoop(SyntheticStilosaPlant &plant, StilosaThermalController &ctrl, float setpointRaw, int durationSec,
                         int flushStart = -1, int flushEnd = -1, float flushFlow = 0.0f, float kff = 0.75f) {
    RunMetrics m{};
    int lastOutside1 = -1;
    for (int s = 0; s < durationSec; ++s) {
        const bool inFlush = (flushStart >= 0 && s >= flushStart && s < flushEnd);
        const float flow = inFlush ? flushFlow : 0.0f;
        float distFF = 0.0f;
        if (inFlush && kff > 0.0f) {
            const float dT = std::max(0.0f, setpointRaw - 20.0f);
            const float pwr = (4.184f * dT + 15.0f / flow) / 0.85f;
            const float te = plant.ts - setpointRaw;
            const float sf = te > 1.0f ? 0.0f : (te >= 0.0f ? 0.7f + 0.3f * (1.0f - te) : 1.0f);
            distFF = flow * pwr * kff * sf;
        }
        const float out = ctrl.step(plant.ts, setpointRaw, flow, inFlush, 20.0f, distFF);
        TEST_ASSERT_TRUE(out >= 0.0f && out <= 1000.0f);
        if (plant.ts > m.peakSensor) {
            m.peakSensor = plant.ts;
        }
        if (std::abs(plant.ts - setpointRaw) > 1.0f) {
            lastOutside1 = s;
        }
        plant.step1s(out / 1000.0f, flow);
    }
    m.finalSensor = plant.ts;
    m.settle1s = (lastOutside1 < durationSec - 1) ? (lastOutside1 + 1) : -1;
    return m;
}

} // namespace

void test_cold_start_fast_and_under_1c_overshoot() {
    SyntheticStilosaPlant plant;
    plant.init(45.4f, 45.4f); // 30.4 °C displayed + 15 °C offset
    StilosaThermalController ctrl;
    ctrl.setGains(160.0f, 0.40f, 0.0f);

    const float targetRaw = 108.0f; // 93 °C displayed + 15 °C offset
    const RunMetrics m = runClosedLoop(plant, ctrl, targetRaw, 320);

    TEST_ASSERT_FLOAT_WITHIN(0.8f, targetRaw, m.finalSensor);
    TEST_ASSERT_TRUE_MESSAGE(m.peakSensor <= targetRaw + 1.0f, "Cold start exceeded +1.0 C overshoot cap");
    TEST_ASSERT_TRUE_MESSAGE(m.settle1s > 0 && m.settle1s <= 230, "Cold start settling too slow");
}

void test_warm_grouphead_restart_under_1c_overshoot() {
    // Reproduces Session #2 (66.7 °C displayed = 81.7 °C raw, hot brass grouphead = 103 °C raw)
    SyntheticStilosaPlant plant;
    plant.init(81.7f, 103.0f);
    StilosaThermalController ctrl;
    ctrl.setGains(160.0f, 0.40f, 0.0f);

    const float targetRaw = 108.0f;
    const RunMetrics m = runClosedLoop(plant, ctrl, targetRaw, 260);

    TEST_ASSERT_FLOAT_WITHIN(0.8f, targetRaw, m.finalSensor);
    TEST_ASSERT_TRUE_MESSAGE(m.peakSensor <= targetRaw + 1.0f, "Warm restart exceeded +1.0 C overshoot cap");
    TEST_ASSERT_TRUE_MESSAGE(m.settle1s > 0 && m.settle1s <= 160, "Warm restart settling too slow");
}

void test_flush_disturbance_recovery_no_overshoot() {
    SyntheticStilosaPlant plant;
    plant.init(108.0f, 103.0f, 0.025f);
    StilosaThermalController ctrl;
    ctrl.setGains(160.0f, 0.40f, 0.0f);
    ctrl.initState(108.0f, 0.025f);

    const float targetRaw = 108.0f;
    const RunMetrics m = runClosedLoop(plant, ctrl, targetRaw, 220, 20, 25, 3.0f, 0.75f);

    TEST_ASSERT_FLOAT_WITHIN(0.6f, targetRaw, m.finalSensor);
    TEST_ASSERT_TRUE_MESSAGE(m.peakSensor <= targetRaw + 1.0f, "Post-flush overshoot exceeded +1.0 C");
}

void test_deep_cold_start_fast_plant_no_dbias_ramp_starvation() {
    // Reproduces Dec 25 deep cold start (13.7 °C displayed = 28.7 °C raw) on slightly
    // faster plant (k'=1.00, tau_s=29 s): dBias must remain 0 during the full-power ramp
    // and settling must stay fast without exceeding +1.0 °C overshoot.
    SyntheticStilosaPlant plant;
    plant.k_p = 1.00f;
    plant.tau_h = 16.0f;
    plant.tau_s = 29.0f;
    plant.dead_time_s = 4;
    plant.a_bg = 0.0019f;
    plant.a_gb = 0.0036f;
    plant.a_ba = 0.00018f;
    plant.init(28.7f, 28.7f);

    StilosaThermalController ctrl;
    ctrl.setGains(160.0f, 0.40f, 0.0f);

    const float targetRaw = 108.0f;
    float peakSensor = 0.0f;
    int tReach92_5 = -1;
    for (int s = 0; s < 300; ++s) {
        const float out = ctrl.step(plant.ts, targetRaw, 0.0f, false, 20.0f, 0.0f);
        TEST_ASSERT_TRUE(out >= 0.0f && out <= 1000.0f);
        if (s < 85) {
            TEST_ASSERT_EQUAL_FLOAT_MESSAGE(0.0f, ctrl.getDisturbanceBias(),
                                            "dBias must stay frozen during full-power cold ramp");
        }
        if (plant.ts > peakSensor) {
            peakSensor = plant.ts;
        }
        if (tReach92_5 < 0 && plant.ts >= targetRaw - 0.5f) {
            tReach92_5 = s;
        }
        plant.step1s(out / 1000.0f, 0.0f);
    }

    TEST_ASSERT_FLOAT_WITHIN(0.6f, targetRaw, plant.ts);
    TEST_ASSERT_TRUE_MESSAGE(peakSensor <= targetRaw + 0.8f, "Deep cold start exceeded +0.8 C overshoot");
    TEST_ASSERT_TRUE_MESSAGE(tReach92_5 > 0 && tReach92_5 <= 215, "Deep cold start took too long to reach 92.5 C");
}

void test_standby_and_nan_safety_reset() {
    StilosaThermalController ctrl;
    ctrl.setGains(160.0f, 0.40f, 0.0f);
    const float out1 = ctrl.step(45.0f, 108.0f);
    TEST_ASSERT_TRUE(out1 > 900.0f);

    // Standby (setpoint <= 0) must immediately return 0 and reset
    TEST_ASSERT_EQUAL_FLOAT(0.0f, ctrl.step(45.0f, 0.0f));
    // NaN sensor reading must immediately return 0 and reset
    TEST_ASSERT_EQUAL_FLOAT(0.0f, ctrl.step(NAN, 108.0f));
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_cold_start_fast_and_under_1c_overshoot);
    RUN_TEST(test_warm_grouphead_restart_under_1c_overshoot);
    RUN_TEST(test_flush_disturbance_recovery_no_overshoot);
    RUN_TEST(test_deep_cold_start_fast_plant_no_dbias_ramp_starvation);
    RUN_TEST(test_standby_and_nan_safety_reset);
    return UNITY_END();
}

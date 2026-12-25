#ifndef STILOSA_THERMAL_CONTROLLER_H
#define STILOSA_THERMAL_CONTROLLER_H

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

/**
 * Custom 4-state Luenberger Disturbance-Observer Predictive Thermal Controller
 * tailor-fit to the DeLonghi Stilosa stainless boiler (GaggiMate Pro Rev 1.1).
 *
 * Fitted from live multi-session telemetry (3 cold starts 13.7–30.4 °C,
 * overshoot/cooldown, warm-grouphead restart, and back-to-back 9-bar shots;
 * RMSE ≈ 0.36–0.50 °C):
 *   k'     = 0.98 °C/s  (full-power heating rate, C_b ≈ 1122 J/K @ 1100 W)
 *   tau_h  = 16.0 s     (heater element thermal storage lag)
 *   tau_s  = 28.0 s     (boiler core -> outer-shell sensor lag)
 *   L      = 4 s        (pure transport dead time)
 *   a_bg   = 0.0019/s, a_gb = 0.0036/s (boiler <-> grouphead thermal sink)
 *   a_ba   = 0.00018/s  (ambient heat loss, T_amb = 22 °C raw)
 *
 * All temperatures are in RAW controller sensor °C (offset-invariant, because
 * the display adds temperatureOffset to setpoint and subtracts it from ct).
 *
 * Runs at 1 Hz (dt = 1.0 s). Pure STL/cmath — zero Arduino/FreeRTOS deps so it
 * can be unit-tested natively via `pio test -e native -f test_stilosa_thermal`.
 */
class StilosaThermalController {
  public:
    static constexpr float DEFAULT_OUTPUT_SPAN = 1000.0f;
    static constexpr size_t DEAD_TIME_S = 4;

    // Identified physical constants for DeLonghi Stilosa (raw sensor °C)
    static constexpr float K_P = 0.98f;
    static constexpr float TAU_H = 16.0f;
    static constexpr float TAU_S = 28.0f;
    static constexpr float A_BG = 0.0019f;
    static constexpr float A_GB = 0.0036f;
    static constexpr float A_BA = 0.00018f;
    static constexpr float T_AMB_RAW = 22.0f;
    static constexpr float WARM_GROUP_KNEE_RAW = 60.0f;
    static constexpr float WARM_GROUP_CAP_RAW = 103.0f;
    static constexpr float FLOW_COOL_COEFF = 4.184f / 1135.0f; // (K/s) / (ml/s * K)

    // Critically damped Luenberger observer innovation gains
    static constexpr float G_S = 0.18f;
    static constexpr float G_B = 0.22f;
    static constexpr float G_D = 0.0012f;

    explicit StilosaThermalController(float outputSpan = DEFAULT_OUTPUT_SPAN) : outputSpan(outputSpan) { reset(); }

    void setGains(float kp, float ki, float kd) {
        gainKp = kp;
        gainKi = ki;
        gainKd = kd;
    }

    float getKp() const { return gainKp; }
    float getKi() const { return gainKi; }
    float getKd() const { return gainKd; }

    void reset() {
        initialized = false;
        uDelay.fill(0.0f);
        delayHead = 0;
        qH = 0.0f;
        tB = 0.0f;
        tG = 0.0f;
        tS = 0.0f;
        dBias = 0.0f;
        integralState = 0.0f;
        prevPredErr = 0.0f;
    }

    // Initialize observer from a known steady state (used both on wake and in tests)
    void initState(float tempRaw, float initialDuty = 0.0f) {
        const float u0 = std::clamp(initialDuty, 0.0f, 1.0f);
        initialized = true;
        uDelay.fill(u0);
        delayHead = 0;
        qH = u0;
        tB = tempRaw;
        // Cold start (< 60 °C raw): grouphead equals boiler temp.
        // Warm restart (>= 60 °C raw): heavy brass grouphead stays warm above boiler shell.
        const float warmLift = std::max(0.0f, (tempRaw - WARM_GROUP_KNEE_RAW) * 0.35f);
        tG = std::min(WARM_GROUP_CAP_RAW, tempRaw + warmLift);
        tS = tempRaw;
        dBias = 0.0f;
        integralState = 0.0f;
        prevPredErr = 0.0f;
    }

    /**
     * Execute one 1 Hz control & observer step.
     * Returns heater command in [0.0f, outputSpan].
     */
    float step(float tempRaw, float setpointRaw, float flowMlPerSec = 0.0f, bool valveOpen = false,
               float incomingWaterTempRaw = 20.0f, float disturbanceFeedforward = 0.0f) {
        if (!std::isfinite(tempRaw) || !std::isfinite(setpointRaw) || setpointRaw <= 0.0f) {
            reset();
            return 0.0f;
        }
        if (!initialized) {
            initState(tempRaw, 0.0f);
        }

        const bool activeFlow = valveOpen && std::isfinite(flowMlPerSec) && flowMlPerSec > 0.01f;
        const float flow = activeFlow ? std::clamp(flowMlPerSec, 0.0f, 25.0f) : 0.0f;
        const float distFF = std::isfinite(disturbanceFeedforward) ? std::max(0.0f, disturbanceFeedforward) : 0.0f;

        // 1) Luenberger measurement update from sensor innovation
        const float innov = tempRaw - tS;
        tS += G_S * innov;
        tB += G_B * innov;
        // Only adapt steady-state heat-loss bias near equilibrium; adapting during a
        // full-power ramp lets minor k'/tau_s mismatch pull dBias negative and starve hold power.
        if (!activeFlow && qH < 0.30f && std::abs(setpointRaw - tempRaw) < 10.0f) {
            dBias = std::clamp(dBias - G_D * innov, -0.08f, 0.08f);
        }

        // 2) Predicted equilibrium boiler core temperature once all in-flight heater energy arrives
        const float dAtTarget =
            std::clamp(A_BG * (setpointRaw - tG) + A_BA * (setpointRaw - T_AMB_RAW) + dBias, 0.005f, 0.18f);
        const float uHoldTarget = dAtTarget / K_P;

        float delaySum = 0.0f;
        for (float u : uDelay) {
            delaySum += u;
        }
        const float excessDutySec =
            (delaySum - static_cast<float>(DEAD_TIME_S) * uHoldTarget) + TAU_H * (qH - uHoldTarget);
        const float tCoast = tB + K_P * excessDutySec;

        // 3) Predictive outer control law + conditional anti-windup integral trim
        const float errPred = setpointRaw - tCoast;
        const float errTrue = setpointRaw - tempRaw;

        const float uHoldFF = uHoldTarget * outputSpan;
        const float pOut = gainKp * errPred;
        const float dOut = (gainKd > 0.0f) ? gainKd * (errPred - prevPredErr) : 0.0f;

        float candIntegral = integralState;
        if (gainKi > 0.0f && std::abs(errPred) < 3.0f && std::abs(errTrue) < 4.5f && !activeFlow) {
            const float maxInt = (0.12f * outputSpan) / gainKi;
            candIntegral = std::clamp(integralState + errTrue, -maxInt, maxInt);
        }

        float sumOut = uHoldFF + pOut + gainKi * candIntegral + dOut + distFF;
        float satOut = std::clamp(sumOut, 0.0f, outputSpan);

        const bool isSaturated = (sumOut < 0.0f || sumOut > outputSpan);
        const bool sameSign = ((errTrue > 0.0f && sumOut > 0.0f) || (errTrue < 0.0f && sumOut < 0.0f));
        if (!(isSaturated && sameSign)) {
            integralState = candIntegral;
        } else {
            sumOut = uHoldFF + pOut + gainKi * integralState + dOut + distFF;
            satOut = std::clamp(sumOut, 0.0f, outputSpan);
        }

        prevPredErr = errPred;
        const float uCmd = satOut / outputSpan;

        // 4) Advance 4-state thermal observer 1.0 s forward (4 x 0.25 s RK2 substeps)
        const float uDelayed = uDelay[delayHead];
        uDelay[delayHead] = uCmd;
        delayHead = (delayHead + 1) % DEAD_TIME_S;

        const float flowK = activeFlow ? (flow * FLOW_COOL_COEFF) : 0.0f;
        const float tIn = std::isfinite(incomingWaterTempRaw) ? incomingWaterTempRaw : 20.0f;

        constexpr int SUBSTEPS = 4;
        constexpr float H = 1.0f / static_cast<float>(SUBSTEPS);
        for (int i = 0; i < SUBSTEPS; ++i) {
            const float dq1 = (uDelayed - qH) / TAU_H;
            const float db1 = K_P * qH - A_BG * (tB - tG) - A_BA * (tB - T_AMB_RAW) - dBias -
                              flowK * std::max(0.0f, tB - tIn);
            const float dg1 = A_GB * (tB - tG);
            const float ds1 = (tB - tS) / TAU_S;

            const float qM = qH + H * dq1;
            const float bM = tB + H * db1;
            const float gM = tG + H * dg1;
            const float sM = tS + H * ds1;

            const float dq2 = (uDelayed - qM) / TAU_H;
            const float db2 = K_P * qM - A_BG * (bM - gM) - A_BA * (bM - T_AMB_RAW) - dBias -
                              flowK * std::max(0.0f, bM - tIn);
            const float dg2 = A_GB * (bM - gM);
            const float ds2 = (bM - sM) / TAU_S;

            qH = std::clamp(qH + 0.5f * H * (dq1 + dq2), 0.0f, 1.0f);
            tB += 0.5f * H * (db1 + db2);
            tG += 0.5f * H * (dg1 + dg2);
            tS += 0.5f * H * (ds1 + ds2);
        }

        // Guard against any non-finite corruption
        if (!std::isfinite(tB) || !std::isfinite(tG) || !std::isfinite(tS) || !std::isfinite(qH)) {
            reset();
            return 0.0f;
        }

        return satOut;
    }

    // Diagnostic getters for unit testing & logging
    float getEstimatedBoilerTemp() const { return tB; }
    float getEstimatedGroupTemp() const { return tG; }
    float getEstimatedSensorTemp() const { return tS; }
    float getDisturbanceBias() const { return dBias; }

  private:
    float outputSpan;
    float gainKp = 160.0f;
    float gainKi = 0.40f;
    float gainKd = 0.0f;

    bool initialized = false;
    std::array<float, DEAD_TIME_S> uDelay{};
    size_t delayHead = 0;
    float qH = 0.0f;
    float tB = 0.0f;
    float tG = 0.0f;
    float tS = 0.0f;
    float dBias = 0.0f;
    float integralState = 0.0f;
    float prevPredErr = 0.0f;
};

#endif // STILOSA_THERMAL_CONTROLLER_H

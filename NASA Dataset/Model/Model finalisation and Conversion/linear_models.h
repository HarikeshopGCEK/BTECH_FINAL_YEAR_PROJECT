#pragma once
// Auto-generated linear models

// SOH: inputs in order: max_voltage_V, min_voltage_V, mean_voltage_V, mean_current_A, mean_temperature_C, max_temperature_C, discharge_time_s, age, soh_prev
static const int SOH_N = 9;
static const float SOH_COEF[9] = {-3.73921553e-02f, 9.55602721e-04f, 1.61720933e-01f, -1.83949612e-02f, -1.79317775e-03f, 1.14764232e-03f, 6.88413036e-06f, -2.30429554e-04f, 8.13919112e-01f};
static const float SOH_INTERCEPT = -2.79552501e-01f;

// RUL: inputs in order: age, soh_s, slope, mean_temperature_C, mean_current_A, v_rel, min_voltage_V
static const int RUL_N = 7;
static const float RUL_COEF[7] = {-2.85799455e-01f, 1.11355977e+02f, 7.83977036e+01f, -8.37968450e-01f, -4.96482970e+01f, 2.67919084e+02f, -9.27160492e-01f};
static const float RUL_INTERCEPT = -9.72854365e+01f;

inline float linear_predict(const float *c, float b, const float *x, int n){ float y=b; for(int i=0;i<n;i++) y+=c[i]*x[i]; return y; }

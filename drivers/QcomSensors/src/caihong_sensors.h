#pragma once
/* OPD2404 (SM8650) ADSP SEE/FastRPC sensor engine for QcomSensors. */
#define CAIHONG_SNS_ALS   0u
#define CAIHONG_SNS_ACCEL 1u
#define CAIHONG_SNS_GYRO  2u

void *CaihongSnsStart(void);
void  CaihongSnsStop(void *handle);
/* Called only for a forced QRTR/FastRPC re-handshake (link recovery/manual reset). */
void  CaihongSnsOnResume(void *handle);
/* Display-off / D3 pause-resume WITHOUT tearing down the QRTR transport.
 * display_on=0 or d3=1 suspends all ADSP subscriptions (0 Hz) and drops the QcomPower
 * bridge to idle latency; display_on=1 && d3=0 immediately re-subscribes active sensors. */
void  CaihongSnsSetPower(void *handle, int display_on, int d3);
/* Host SET_FEATURE Reporting State transitions: gate ADSP subscribe/cancel per sensor. */
void  CaihongSnsSetHostFeature(void *handle, uint32_t sensor, int enabled);
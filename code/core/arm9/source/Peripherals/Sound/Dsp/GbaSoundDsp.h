#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// 0 = ARM7 sound backend, 1 = DSi Teak DSP sound backend
extern volatile u32 gGbaSoundUseDsp;

bool gbas_dspInit(bool enableDsp);
void gbas_dspShutdown(void);
void gbas_dspReset(bool keepPaused);
void gbas_dspSetPaused(bool paused);
bool gbas_dspIsPaused(void);
bool gbas_dspIs47kHz(void);
const char* gbas_dspGetStatusString(void);

void gbas_dspWriteReg(u32 regOffset, u32 value, u32 length, bool syncFifoReset);
void gbas_dspSetTimerReload(u32 timer, u32 reload);
void gbas_dspSetTimerControl(u32 timer, u32 control);
void gbas_dspSetTimer32(u32 timer, u32 reloadAndControl);

void gbas_dspWriteFifo32(u32 channel, u32 value);
void gbas_dspWriteFifoMasked(u32 channel, u32 byteOffset, u32 value, u32 length);
void gbas_dspWriteFifoDmaBurst(u32 fifoChannel, u32 dmaChannelIdx, const u32* words4);
bool gbas_dspIsDmaRequested(u32 channel);
void gbas_dspClearDmaReq(u32 channel);

u32 gbas_dspReadSoundCntX(void);
void gbas_dspIrqHandler(void);

#ifdef __cplusplus
}
#endif

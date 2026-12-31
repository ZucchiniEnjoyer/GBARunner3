#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// 0 = ARM7 sound backend, 1 = DSi Teak DSP sound backend
extern volatile u32 gGbaSoundUseDsp;

bool gbas_dspInit(bool enableDsp);
void gbas_dspShutdown(void);
bool gbas_dspReset(bool keepPaused);
void gbas_dspSetPaused(bool paused);
bool gbas_dspIsPaused(void);
bool gbas_dspIs47kHz(void);
const char* gbas_dspGetStatusString(void);
void gbas_dspFormatDebugInfo(char* out, u32 outSize);

void gbas_dspWriteReg(u32 regOffset, u32 value, u32 length, bool syncFifoReset);
void gbas_dspSetTimer(u32 timerAndOp, u32 value);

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

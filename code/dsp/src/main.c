#include "teak/teak.h"
#include "gbaAudio.h"
#include "ipc.h"

int main(void)
{
    icu_init();
    dma_init();
    gbaa_init();
    gbaa_start();
    ipc_init();

    while (1)
    {
        // All work is interrupt-driven:
        //   INT0 = APBP CMD1 IPC command queue drain
        //   INT1 = BTDMP0 audio sample mixer
    }

    return 0;
}

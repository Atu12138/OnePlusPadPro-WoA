#include <assert.h>
#include "../src/a740_memory.h"

int main(void)
{
    assert(A740_DDR_REPORTED_HZ == 9600000000ULL);
    assert(A740_DDR_MAX_HZ == 9600000000ULL);
    assert(A740_DDR_CLOCK_HZ * 2ULL / 1000000ULL == 9600ULL);
    assert(A740_DDR_BUS_TOP_KBPS == 16500000ULL);
    assert(A740_DDR_PEAK_BYTES_PER_SEC == 66000000000ULL); /* 66 GB/s: live.dts bus-max x 4 channels */
    return 0;
}

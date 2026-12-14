#include <stdint.h>
#include "rts-controls-freestanding32.h"
#include "original-budget.inc"

struct OriginalBudget {
    int32_t allocation;
    uint32_t start;
    int32_t count;
};

static const uintptr_t original_address = 0x407600;

void map_budget_reference(void) {
    static const uintptr_t pages[] = {0x400000, 0x6a0000, 0x6e0000};
    const unsigned page_size = 0x10000;
    for (unsigned i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i) {
        void *page = (void *)pages[i];
        assert(mmap(page, page_size, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == page);
    }
    memcpy((void *)original_address, originalBudgetBody, sizeof(originalBudgetBody));
    int status;
    __asm__ volatile("int $0x80"
                     : "=a"(status)
                     : "a"(125), "b"(0x400000), "c"(page_size), "d"(PROT_READ | PROT_EXEC)
                     : "memory");
    assert(status == 0);
}

int32_t read_budget_reference(int32_t allocation, uint32_t start, int32_t count,
                              uint32_t mode, uint32_t enabled, uint32_t divisor) {
    *(volatile uint32_t *)0x6e1f64 = mode;
    *(volatile uint32_t *)0x6a4910 = enabled;
    *(volatile uint32_t *)0x6a4914 = divisor;
    const struct OriginalBudget budget = {allocation, start, count};
    typedef int32_t (__attribute__((thiscall)) *BudgetCheck)(const struct OriginalBudget *);
    return ((BudgetCheck)original_address)(&budget);
}

void verify_budget_reference(void) {
    assert(memcmp((const void *)original_address, originalBudgetBody,
                  sizeof(originalBudgetBody)) == 0);
}

void report_budget_samples(const char *format, unsigned samples) {
    printf(format, samples);
}

void fail_budget_case(unsigned line) {
    failed(line);
}

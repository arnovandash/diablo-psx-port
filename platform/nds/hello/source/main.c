#include <nds.h>
#include <nds/arm9/peripherals/slot2.h>
#include <fat.h>
#include <stdio.h>
#include <sys/stat.h>

int main(void)
{
    consoleDemoInit();
    printf("Diablo PSX -> NDS Probe (M0)\n");
    printf("----------------------------\n\n");

    if (peripheralSlot2InitDefault()) {
        printf("Slot-2: %s\n", peripheralSlot2GetName());
        if (peripheralSlot2Open(SLOT2_PERIPHERAL_EXTRAM)) {
            uint16_t *ram = peripheralSlot2RamStart();
            uint32_t size_kb = peripheralSlot2RamSize() / 1024;
            uint32_t banks = peripheralSlot2RamBanks();
            printf("ExtRAM: %lu KB (%lu banks)\n", (unsigned long)size_kb, (unsigned long)banks);
            printf("Base  : %p\n", (void *)ram);

            /* Quick 16-bit write/readback test on the first 4 bytes */
            ram[0] = 0xCAFE;
            ram[1] = 0xBABE;
            printf("Test  : %04X %04X (%s)\n",
                   ram[0], ram[1],
                   (ram[0] == 0xCAFE && ram[1] == 0xBABE) ? "PASS" : "FAIL");
        } else {
            printf("ExtRAM: open failed\n");
        }
    } else {
        printf("Slot-2: none detected\n");
    }

    printf("\n");
    if (fatInitDefault()) {
        struct stat st;
        int has_vcd = (stat("fat:/diablo/vcd.idx", &st) == 0);
        printf("FAT   : mounted\n");
        printf("VCD   : %s\n", has_vcd ? "fat:/diablo/vcd.idx OK" : "fat:/diablo/vcd.idx missing");
    } else {
        printf("FAT   : not mounted (no DLDI)\n");
    }

    printf("\nPress buttons (START+SEL exit)\n");
    while (1) {
        swiWaitForVBlank();
        scanKeys();
        uint32_t keys = keysHeld();
        printf("\x1b[14;0HKeys: %08lX        ", (unsigned long)keys);
        if ((keys & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT))
            break;
    }

    return 0;
}

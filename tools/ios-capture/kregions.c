// List kernel VM regions (mach_vm_region only; reads NO kernel memory).
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
extern kern_return_t task_for_pid(mach_port_t, int, mach_port_t *);
extern kern_return_t mach_vm_region(vm_map_t, uint64_t *, uint64_t *, vm_region_flavor_t,
                                    vm_region_info_t, mach_msg_type_number_t *, mach_port_t *);
int main(int argc, char **argv) {
    uint64_t start = argc > 1 ? strtoull(argv[1], 0, 16) : 0xfffffff007000000ull;
    uint64_t end = argc > 2 ? strtoull(argv[2], 0, 16) : 0xfffffff040000000ull;
    mach_port_t kt = MACH_PORT_NULL;
    if (task_for_pid(mach_task_self(), 0, &kt) || !kt) { printf("no kernel task port\n"); return 1; }
    uint64_t addr = start, size = 0;
    for (int n = 0; n < 4000 && addr < end; n++) {
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t cnt = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t obj;
        kern_return_t kr = mach_vm_region(kt, &addr, &size, VM_REGION_EXTENDED_INFO,
                                          (vm_region_info_t)&info, &cnt, &obj);
        if (kr) { printf("mach_vm_region = %#x at %#llx\n", kr, addr); break; }
        if (addr >= end) break;
        printf("%#llx %#llx prot %d tag %u resident %u wired? share %d\n", addr, size, info.protection,
               info.user_tag, info.pages_resident, info.share_mode);
        addr += size;
    }
    return 0;
}

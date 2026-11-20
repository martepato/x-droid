// Does this jailbreak expose a working kernel task port?
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
extern kern_return_t task_for_pid(mach_port_t, int, mach_port_t *);
extern kern_return_t mach_vm_region(vm_map_t, uint64_t *, uint64_t *, vm_region_flavor_t,
                                    vm_region_info_t, mach_msg_type_number_t *, mach_port_t *);
extern kern_return_t mach_vm_read_overwrite(vm_map_t, uint64_t, uint64_t, uint64_t, uint64_t *);
int main(void) {
    mach_port_t kt = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), 0, &kt);
    printf("task_for_pid(0) = %#x port %#x\n", kr, kt);
    if (!kt) return 1;
    uint64_t addr = 0xfffffff000000000ull, size = 0;
    int n = 0;
    while (n < 12) {
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t obj;
        kr = mach_vm_region(kt, &addr, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &cnt, &obj);
        if (kr) { printf("mach_vm_region = %#x\n", kr); break; }
        printf("region %#llx size %#llx prot %d\n", addr, size, info.protection);
        uint32_t magic = 0; uint64_t got = 0;
        kr = mach_vm_read_overwrite(kt, addr, 4, (uint64_t)&magic, &got);
        printf("   read = %#x magic %#x\n", kr, magic);
        addr += size; n++;
    }
    return 0;
}

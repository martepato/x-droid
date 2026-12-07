// List the kernel map's leaf entries (mach_vm_region_recurse into submaps;
// reads NO kernel memory): start, end, depth, protection, user tag,
// resident pages, share mode, object id. For finding the kernel image's
// segments (the slide) and the exact bounds of entries that a later
// whole-entry read may copy without clipping them.
//
//   krecurse [START [END]]   (default: the whole kernel range)
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
extern kern_return_t task_for_pid(mach_port_t, int, mach_port_t *);
extern kern_return_t mach_vm_region_recurse(vm_map_t, uint64_t *, uint64_t *, natural_t *,
                                            vm_region_recurse_info_t, mach_msg_type_number_t *);
int main(int argc, char **argv) {
    uint64_t addr = argc > 1 ? strtoull(argv[1], 0, 16) : 0xffffffd000000000ull;
    uint64_t end = argc > 2 ? strtoull(argv[2], 0, 16) : 0xfffffffffffff000ull;
    mach_port_t kt = MACH_PORT_NULL;
    if (task_for_pid(mach_task_self(), 0, &kt) || !kt) { printf("no kernel task port\n"); return 1; }
    natural_t depth = 0;
    for (int n = 0; n < 200000 && addr < end; n++) {
        uint64_t size = 0;
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t cnt = VM_REGION_SUBMAP_INFO_COUNT_64;
        natural_t d = depth;
        const uint64_t want = addr;
        kern_return_t kr = mach_vm_region_recurse(kt, &addr, &size, &d, (vm_region_recurse_info_t)&info, &cnt);
        if (kr) { printf("recurse = %#x at %#llx\n", kr, (unsigned long long)addr); break; }
        if (addr >= end) break;
        /* a submap: look into it from where the walk is (the call moved addr
         * back to the submap's start) */
        if (info.is_submap) { depth = d + 1; if (addr < want) addr = want; continue; }
        if (addr + size <= want) { addr = want; depth = 0; continue; }
        printf("%#llx %#llx d%u prot %d/%d tag %u res %u share %d obj %#x\n", (unsigned long long)addr,
               (unsigned long long)(addr + size), d, info.protection, info.max_protection, info.user_tag,
               info.pages_resident, info.share_mode, info.object_id);
        addr += size;
        depth = 0;
    }
    return 0;
}

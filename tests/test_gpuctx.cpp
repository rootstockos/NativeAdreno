/* SPDX-License-Identifier: MIT */
/* The GPU context's kernel buffers over a software SMMU register peer: the bring-up declares them synchronized, a process address
 * space maps and unmaps all of them without CPU cache maintenance, and the one store the driver makes through its own mapping
 * (the table-switch probe) is cleaned where it is made. gpu-maint-all=1 gives the maintenance at every map and unmap back. */
#include "XnuMemoryFixture.h"
#include "NativeAdrenoGpuContext.h"
#include <cstdio>
#include <cstring>
#include <vector>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
IOReturn NativeAdrenoQueryCpu4K(NativeAdrenoCpuState *state)
{CHECK(state);*state={};return kIOReturnSuccess;}
/* Maintenance through a kernel mapping: every call, with its operation and size. */
struct Call {void *mapping;size_t bytes;unsigned op;};
static std::vector<Call> calls;
IOReturn NativeAdrenoMaintainOwnedPages(void *mapping,size_t bytes,NativeAdrenoCacheOperation op)
{CHECK(mapping && bytes && op<=NativeAdrenoInvalidate);calls.push_back({mapping,bytes,(unsigned)op});return kIOReturnSuccess;}
static int test_private_pages=-1;   /* the boot argument, -1: not given */
extern "C" boolean_t PE_parse_boot_argn(const char *name,void *out,int bytes)
{
    if(test_private_pages<0 || std::strcmp(name,"gpu-private-pages") || bytes!=4)return 0;
    std::memcpy(out,&test_private_pages,4);return 1;
}
#define SMMU_BYTES 0x40000
alignas(8) static uint32_t mmio[SMMU_BYTES/4];
static void reset()
{
    std::memset(mmio,0,sizeof(mmio));
    mmio[0]=0x002f0406;mmio[0x20/4]=0x4c017e18;mmio[0x24/4]=0x40000016;mmio[0x28/4]=0x1433;
    for(unsigned i=0;i<24;++i)mmio[(0xc00+4*i)/4]=0x20000;   /* every S2CR FAULT, every SMR invalid */
}
static void noteRead(size_t at);
static int read32(void *,size_t at,uint32_t *v){CHECK(at%4==0 && at<=SMMU_BYTES-4);noteRead(at);*v=mmio[at/4];return 0;}
static int read64(void *,size_t at,uint64_t *v){CHECK(at%8==0 && at<=SMMU_BYTES-8);std::memcpy(v,mmio+at/4,8);return 0;}
static std::vector<size_t> fault_reads;   /* the fault record's registers read since the last clear of FSR */
static size_t reads_at_clear;   /* at the first clear */
static unsigned clears;
static int write32(void *,size_t at,uint32_t v)
{
    CHECK(at%4==0 && at<=SMMU_BYTES-4);
    if((at&0xfff)==0x58 && at>=0x20000) {if(!clears++)reads_at_clear=fault_reads.size();fault_reads.clear();}
    if((at&0xfff)==0x58 && at>=0x20000) {mmio[at/4]&=~v;return 0;}   /* context FSR is write-one-to-clear */
    mmio[at/4]=v;return 0;
}
static int write64(void *,size_t at,uint64_t v){CHECK(at%8==0 && at<=SMMU_BYTES-8);std::memcpy(mmio+at/4,&v,8);return 0;}
static int barrier(void *){return 0;}
static void noteRead(size_t at) {if(at>=0x20000 && ((at&0xfff)==0x60 || (at&0xfff)==0x64 || (at&0xfff)==0x68 || (at&0xfff)==0x6c))fault_reads.push_back(at);}
/* How many of the calls from `first` on were made on one of the context's buffers, and with which operation. */
static unsigned onBuffers(const NativeAdrenoGpuContext &context,size_t first,unsigned op)
{
    unsigned found=0;
    for(size_t c=first;c<calls.size();++c)for(unsigned i=0;i<GpuBufferCount;++i)
        if(calls[c].mapping==context.buffer(i).mapping() && calls[c].op==op)++found;
    return found;
}
/* A mapped buffer's permissions as the SMMU reads them, from the first page's leaf descriptor: AP[1] (bit 6) set lets unprivileged
 * accesses in, AP[2] (bit 7) makes it read-only, XN and PXN (53, 54) forbid execution. */
static void checkLeaves(const NativeAdrenoGpuContext &context,const NativeAdrenoVm &vm,bool all_open)
{
    for(unsigned i=0;i<GpuBufferCount;++i) {
        uint64_t at=0,leaf=0;
        CHECK(vm.leafPhysical(context.buffer(i).spans()[0].physical,&at,&leaf));
        const bool open=all_open || i==0 || i==4;   /* the SQE's instructions and the scratch page */
        CHECK(((leaf>>6)&1)==(open?1u:0u) && ((leaf>>7)&1)==(i?0u:1u) && ((leaf>>53)&3)==(i?3u:0u));
    }
}
int main()
{
    const ArmSmmu4KIo io{mmio,SMMU_BYTES,read32,read64,write32,write64,barrier};
    const unsigned slots[2]={0,1};const uint16_t sids[2]={0,1};
    native_adreno_maint_all=0;
    reset();
    static NativeAdrenoGpuContext context;
    NativeAdrenoGmuContextReport report;
    CHECK(context.bringUp(&io,0,2,slots,sids,nullptr,&report)==kIOReturnSuccess && context.ready());
    size_t kib=0;
    for(unsigned i=0;i<GpuBufferCount;++i) {CHECK(context.buffer(i).synchronized());kib+=context.buffer(i).bytes()>>10;}
    CHECK(kib==9432);   /* what every submission used to clean and invalidate in each process table */
    /* Each buffer: the zero fill cleaned, then cleaned and dropped as it is declared; the map into the kernel table adds nothing. */
    CHECK(onBuffers(context,0,NativeAdrenoClean)==GpuBufferCount && onBuffers(context,0,NativeAdrenoCleanInvalidate)==GpuBufferCount &&
        onBuffers(context,0,NativeAdrenoInvalidate)==0);
    CHECK(native_adreno_sync_skips[0]==GpuBufferCount);
    CHECK(context.enableSwitching()==kIOReturnSuccess);
    /* A process address space maps every buffer at its fixed address and no CPU cache line is touched for it. */
    NativeAdrenoProcessVm *space=nullptr;
    size_t mark=calls.size();
    CHECK(context.createVm(&space)==kIOReturnSuccess && space && space->vm() && space->vm()->objectCount()==GpuBufferCount);
    for(unsigned op=NativeAdrenoClean;op<=NativeAdrenoInvalidate;++op)CHECK(onBuffers(context,mark,op)==0);
    CHECK(native_adreno_sync_skips[0]==2*GpuBufferCount);
    checkLeaves(context,*context.vm(),false);checkLeaves(context,*space->vm(),false);
    /* A submission's pass over that table: nothing to visit, eleven mappings left alone. */
    const uint64_t left=native_adreno_maint_kind[NativeAdrenoKindDriver][2],visited=native_adreno_maint_walk[1];
    mark=calls.size();
    CHECK(space->vm()->publishMapped()==kIOReturnSuccess && calls.size()==mark);
    CHECK(native_adreno_maint_kind[NativeAdrenoKindDriver][2]==left+GpuBufferCount && native_adreno_maint_walk[1]==visited);
    /* The probe's store goes through the kernel's mapping of the scratch page: that page is cleaned there. */
    uint64_t handle=0,iova=0;size_t bytes=0;
    mark=calls.size();
    CHECK(context.probeBuffer(space,&handle,&iova,&bytes)==kIOReturnSuccess && handle && iova==GpuScratchIova+0xF00 && bytes==4);
    CHECK(calls.size()==mark+1 && calls[mark].mapping==context.buffer(4).mapping() && calls[mark].bytes==GpuPageBytes &&
        calls[mark].op==NativeAdrenoClean);
    CHECK(static_cast<const uint32_t *>(context.buffer(4).mapping())[0xF00/4]!=0);
    /* Its teardown unmaps them without invalidating: ten are writable, the SQE is not. */
    mark=calls.size();
    CHECK(context.destroyVm(space)==kIOReturnSuccess && onBuffers(context,mark,NativeAdrenoInvalidate)==0);
    CHECK(native_adreno_sync_skips[1]==GpuBufferCount-1 && context.liveVms()==0);
    /* The comparison: every map cleans and invalidates what the GPU may write (and cleans the read-only SQE), every unmap
     * invalidates the writable ones. */
    native_adreno_maint_all=1;
    mark=calls.size();
    CHECK(context.createVm(&space)==kIOReturnSuccess);
    CHECK(onBuffers(context,mark,NativeAdrenoCleanInvalidate)==GpuBufferCount-1 && onBuffers(context,mark,NativeAdrenoClean)==1);
    mark=calls.size();
    CHECK(space->vm()->publishMapped()==kIOReturnSuccess && onBuffers(context,mark,NativeAdrenoCleanInvalidate)==GpuBufferCount);
    mark=calls.size();
    CHECK(context.destroyVm(space)==kIOReturnSuccess && onBuffers(context,mark,NativeAdrenoInvalidate)==GpuBufferCount-1);
    native_adreno_maint_all=0;
    /* A fault: seen without being touched, read whole before the status is written back, and gone after. 0x400 is the format, not a fault. */
    {
        const size_t cb=0x20000;
        mmio[(cb+0x58)/4]=0x400;
        uint32_t fault[4]={};
        CHECK(!context.faultLatched() && context.endFault(fault)==kIOReturnSuccess && !fault[0]);
        mmio[(cb+0x58)/4]=0x80000408;mmio[(cb+0x60)/4]=0x200000;mmio[(cb+0x64)/4]=0;mmio[(cb+0x68)/4]=0x13;mmio[(cb+0x6c)/4]=0x103;
        uint32_t block=1;
        CHECK(context.faultLatched() && context.faultLatched() && mmio[(cb+0x58)/4]==0x80000408);
        fault_reads.clear();clears=0;
        CHECK(context.endFault(fault,&block)==kIOReturnSuccess && clears==1 && reads_at_clear==4 && block==0x103);
        CHECK(fault[0]==0x80000008 && fault[1]==0x200000 && !fault[2] && fault[3]==0x13 && !context.faultLatched());
        std::puts("PASS: a latched fault is read whole, then cleared");
    }
    /* gpu-private-pages=0: a second bring-up leaves every buffer open, in both kinds of table. */
    {
        reset();test_private_pages=0;
        static NativeAdrenoGpuContext open;
        CHECK(open.bringUp(&io,0,2,slots,sids,nullptr,&report)==kIOReturnSuccess && open.enableSwitching()==kIOReturnSuccess);
        CHECK(!native_adreno_private_pages && open.createVm(&space)==kIOReturnSuccess);
        checkLeaves(open,*open.vm(),true);checkLeaves(open,*space->vm(),true);
        CHECK(open.destroyVm(space)==kIOReturnSuccess);
    }
    std::printf("PASS: rings, memptrs, power-up list and preemption records are private in the kernel's and a process's table, the SQE and "
        "the scratch page are not; gpu-private-pages=0 opens them\n");
    std::printf("PASS: GPU context bring-up declares its 11 buffers (9432 KiB) synchronized; a process address space maps, submits over "
        "and unmaps them with no CPU cache maintenance; the probe cleans the page it stored into; gpu-maint-all restores the passes\n");
}
IOReturn NativeAdrenoSetPagesCacheMode(const NativeAdrenoPhysicalSpan *spans,size_t count,bool){return spans && count?kIOReturnSuccess:kIOReturnBadArgument;}
IOReturn NativeAdrenoReassertWriteCombined(const NativeAdrenoPhysicalSpan *spans,size_t count,uint32_t *reset)
{return spans && count && reset?kIOReturnSuccess:kIOReturnBadArgument;}
IOReturn NativeAdrenoMaintainPhysicalPages(uint64_t physical,size_t bytes,NativeAdrenoCacheOperation op)
{
    if(!physical || !bytes || ((physical|bytes)&4095) || op>NativeAdrenoInvalidate)std::abort();
    ++fixture.physical_calls;fixture.physical_bytes+=bytes;return kIOReturnSuccess;
}

/* SPDX-License-Identifier: MIT */
#ifndef NATIVE_ADRENO_FAULT_LOG_H
#define NATIVE_ADRENO_FAULT_LOG_H
#include <stdint.h>
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <stdio.h>
#endif
/* The GPU's SMMU faults, counted by a look every hang check period. The context bank latches the first fault and marks later ones in
 * FSR.MULTI, so one that is never cleared hides all that follow. It is cleared only when everything submitted before it was seen has
 * completed: until then the job that faulted may still turn into a hang, and the hang's report needs the fault as it is. Two looks,
 * one count: a count is therefore "at least one fault", and says when it was more. No lock: the caller's. */
class NativeAdrenoFaultLog final {
public:
    enum : uint32_t {Multi=1u<<31,Permission=1u<<3,Translation=1u<<1,Write=1u<<4,Privileged=1u<<5};   /* FSR, FSR, FSR, FSYNR0, FSYNR0 */
    enum : uint64_t {LineEveryUs=1000000};
    struct Counts {uint32_t faults,writes,refused,privileged,many;};
private:
    Counts counts_{};
    uint32_t last_[4]{},mark_=0,printed_=0;
    int32_t pid_=0,seen_pid_=0;
    bool waiting_=false;
    uint64_t last_us_=0,line_us_=0;
public:
    /* A fault is latched and not counted yet. issued: the newest fence then; pid: whose table the bank held (a guess: up to a period late). */
    void sight(uint32_t issued,int32_t pid) {if(!waiting_) {waiting_=true;mark_=issued;seen_pid_=pid;}}
    bool waiting() const {return waiting_;}
    /* Every fence up to `retired` has completed: nothing that ran when the fault was seen can hang any more. */
    bool due(uint32_t retired) const {return waiting_ && (int32_t)(retired-mark_)>=0;}
    /* What endFault read and cleared: FSR, FAR lo, FAR hi, FSYNR0. An empty FSR (another path ended it) counts nothing. */
    bool count(const uint32_t fault[4],uint64_t now_us)
    {
        const int32_t pid=waiting_?seen_pid_:0;
        waiting_=false;
        if(!fault[0])return false;
        for(unsigned i=0;i<4;++i)last_[i]=fault[i];
        pid_=pid;last_us_=now_us;
        ++counts_.faults;
        if(fault[3]&Write)++counts_.writes;
        if(fault[0]&Permission)++counts_.refused;
        if(fault[3]&Privileged)++counts_.privileged;
        if(fault[0]&Multi)++counts_.many;
        return true;
    }
    /* The log line for what was counted since the last one; at most one per LineEveryUs, the rest waits for a later look. */
    bool line(char *text,size_t bytes,uint64_t now_us)
    {
        if(printed_==counts_.faults || (printed_ && now_us-line_us_<LineEveryUs))return false;
        const uint32_t since=counts_.faults-printed_;
        printed_=counts_.faults;line_us_=now_us;
        snprintf(text,bytes,"#%u (+%u) fsr=%x far=%x:%08x fsynr=%x %s %s by %s%s pid=%d",counts_.faults,since,last_[0],last_[2],last_[1],last_[3],
            last_[0]&Permission?"refused":last_[0]&Translation?"unmapped":"failed",last_[3]&Write?"write":"read",
            last_[3]&Privileged?"the CP":"a program",last_[0]&Multi?", more than one":"",pid_);
        return true;
    }
    const Counts &counts() const {return counts_;}
    /* For the board, 12 words: the five counts, FSR, FAR lo, FAR hi, FSYNR0, pid, the last fault's time (us, lo and hi). */
    void copy(volatile uint32_t *out) const
    {
        out[1]=counts_.writes;out[2]=counts_.refused;out[3]=counts_.privileged;out[4]=counts_.many;
        for(unsigned i=0;i<4;++i)out[5+i]=last_[i];
        out[9]=(uint32_t)pid_;out[10]=(uint32_t)last_us_;out[11]=(uint32_t)(last_us_>>32);
        out[0]=counts_.faults;
    }
};
#endif

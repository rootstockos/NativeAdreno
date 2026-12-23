/* SPDX-License-Identifier: MIT */
/* NativeAdrenoFaultLog: when a latched fault may be cleared, what is counted and how often a line is due. */
#include "NativeAdrenoFaultLog.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main()
{
    NativeAdrenoFaultLog log;char text[400];
    uint64_t now=5000000;
    CHECK(!log.waiting() && !log.due(0) && !log.line(text,sizeof text,now));
    /* Seen with fence 10 the newest: only when 10 is done nothing that ran then can still hang. A later look does not move the mark. */
    log.sight(10,42,"9 a[7] r1 x2, 10 b[8] r0 x1 running");log.sight(20,43,"20 c[9]");
    CHECK(log.waiting() && !log.due(8) && !log.due(9) && log.due(10) && log.due(11));
    const uint32_t read_null[4]={0x80000002,0x2c00,0,0x3};
    CHECK(log.count(read_null,now,0x103) && !log.waiting() && !log.due(100));
    CHECK(log.counts().faults==1 && log.counts().writes==0 && log.counts().refused==0 && log.counts().many==1 && log.counts().privileged==0);
    CHECK(log.line(text,sizeof text,now));
    CHECK(!std::strcmp(text,"#1 (+1) fsr=80000002 far=0:00002c00 fsynr=3/103 unmapped read by a program, more than one pid=42 "
        "jobs: 9 a[7] r1 x2, 10 b[8] r0 x1 running"));
    CHECK(!log.line(text,sizeof text,now+5000000));   /* nothing new */
    /* LineBurst faults at once have a line each, without the jobs and the block of the one before. */
    const uint32_t refused[4]={0x8,0x200000,0,0x13},cp[4]={0x8,0x300004,1,0x33};
    now+=60000000;
    for(uint32_t i=0;i<NativeAdrenoFaultLog::LineBurst;++i) {
        log.sight(30,7);CHECK(log.count(refused,now) && log.line(text,sizeof text,now));
        CHECK(std::strstr(text,"(+1)") && std::strstr(text,"fsynr=13/0 refused write by a program pid=7") && !std::strstr(text,"jobs"));
    }
    /* Then one line when a second is over, with all that came since. */
    log.sight(31,7);CHECK(log.count(refused,now+500000) && !log.line(text,sizeof text,now+500000));
    log.sight(32,8);CHECK(log.count(cp,now+999999) && !log.line(text,sizeof text,now+999999));
    CHECK(log.line(text,sizeof text,now+1000000) && std::strstr(text,"#11 (+2)") && std::strstr(text,"far=1:00300004") && std::strstr(text,"refused write by the CP pid=8"));
    log.sight(33,7);CHECK(log.count(refused,now+1500000) && !log.line(text,sizeof text,now+1500000) && log.line(text,sizeof text,now+2000000));
    CHECK(log.counts().faults==12 && log.counts().writes==11 && log.counts().refused==11 && log.counts().privileged==1);
    /* Another path ended it first: the wait is over, nothing is counted, and the jobs seen with it are forgotten. */
    const uint32_t none[4]={};
    log.sight(40,1,"40 d[1]");CHECK(!log.count(none,now) && !log.waiting() && log.counts().faults==12);
    now+=60000000;CHECK(log.count(refused,now) && log.line(text,sizeof text,now) && !std::strstr(text,"jobs"));
    /* Fence numbers wrap. */
    log.sight(0xfffffffe,1);CHECK(!log.due(0xfffffffd) && log.due(0xfffffffe) && log.due(3));CHECK(log.count(refused,now));
    volatile uint32_t out[12]={};log.copy(out);
    CHECK(out[0]==14 && out[1]==13 && out[2]==13 && out[3]==1 && out[4]==1 && out[5]==8 && out[6]==0x200000 && !out[7] && out[8]==0x13 && out[9]==1 &&
        out[10]==(uint32_t)now && out[11]==(uint32_t)(now>>32));
    std::puts("PASS: a fault is counted once everything before it is done and names its jobs, a short burst has a line each, then one per second, none lost from the count");
}

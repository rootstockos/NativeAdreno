/* SPDX-License-Identifier: MIT */
/* NativeAdrenoFaultLog: when a latched fault may be cleared, what is counted and how often a line is due. */
#include "NativeAdrenoFaultLog.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
int main()
{
    NativeAdrenoFaultLog log;char text[160];
    uint64_t now=5000000;
    CHECK(!log.waiting() && !log.due(0) && !log.line(text,sizeof text,now));
    /* Seen with fence 10 the newest: only when 10 is done nothing that ran then can still hang. A later look does not move the mark. */
    log.sight(10,42);log.sight(20,43);
    CHECK(log.waiting() && !log.due(8) && !log.due(9) && log.due(10) && log.due(11));
    const uint32_t read_null[4]={0x80000002,0x2c00,0,0x3};
    CHECK(log.count(read_null,now) && !log.waiting() && !log.due(100));
    CHECK(log.counts().faults==1 && log.counts().writes==0 && log.counts().refused==0 && log.counts().many==1 && log.counts().privileged==0);
    CHECK(log.line(text,sizeof text,now));
    CHECK(!std::strcmp(text,"#1 (+1) fsr=80000002 far=0:00002c00 fsynr=3 unmapped read by a program, more than one pid=42"));
    CHECK(!log.line(text,sizeof text,now+5000000));   /* nothing new */
    /* Three more within one second: one line, when the second is over, with all three. */
    const uint32_t refused[4]={0x8,0x200000,0,0x13},cp[4]={0x8,0x300004,1,0x33};
    now+=5000000;
    log.sight(30,7);CHECK(log.count(refused,now) && log.line(text,sizeof text,now) && std::strstr(text,"#2 (+1)") && std::strstr(text,"refused write by a program pid=7"));
    log.sight(31,7);CHECK(log.count(refused,now+500000) && !log.line(text,sizeof text,now+500000));
    log.sight(32,8);CHECK(log.count(cp,now+999999) && !log.line(text,sizeof text,now+999999));
    CHECK(log.line(text,sizeof text,now+1000000) && std::strstr(text,"#4 (+2)") && std::strstr(text,"far=1:00300004") && std::strstr(text,"refused write by the CP pid=8"));
    CHECK(log.counts().faults==4 && log.counts().writes==3 && log.counts().refused==3 && log.counts().privileged==1);
    /* Another path ended it first: the wait is over, nothing is counted. */
    const uint32_t none[4]={};
    log.sight(40,1);CHECK(!log.count(none,now) && !log.waiting() && log.counts().faults==4);
    /* Fence numbers wrap. */
    log.sight(0xfffffffe,1);CHECK(!log.due(0xfffffffd) && log.due(0xfffffffe) && log.due(3));CHECK(log.count(refused,now));
    volatile uint32_t out[12]={};log.copy(out);
    CHECK(out[0]==5 && out[1]==4 && out[2]==4 && out[3]==1 && out[4]==1 && out[5]==8 && out[6]==0x200000 && !out[7] && out[8]==0x13 && out[9]==1 &&
        out[10]==(uint32_t)now && out[11]==(uint32_t)(now>>32));
    std::puts("PASS: a fault is counted once everything before it is done, one line per second at most, none lost from the count");
}

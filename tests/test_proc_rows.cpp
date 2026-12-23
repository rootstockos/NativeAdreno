/* SPDX-License-Identifier: MIT */
/* The table of GPU time per process (nativeAdrenoPerfProcRow): what a reader sees that takes the difference of two readings by pid. */
#include "XnuMemoryFixture.h"
#include "NativeAdrenoSubmit.h"
#include <cstdio>
#include <map>
#include <random>
#include <vector>
#define CHECK(x) do {if(!(x)) {std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1;}} while(0)
static std::vector<uint32_t> perf(NativeAdrenoPerfWords,0);
static volatile uint32_t *submit(uint32_t pid,bool *fresh)
{
    volatile uint32_t *row=nativeAdrenoPerfProcRow(perf.data(),pid,fresh);
    if(*fresh)row[0]=pid;
    row[6]=row[6]+1;row[7]=row[7]+pid;row[22]=row[22]+1;row[53]=row[53]+1;
    return row;
}
static unsigned rows(uint32_t pid) {
    unsigned n=0;
    for(unsigned r=0;r<NativeAdrenoPerfProcs;++r)n+=perf[NativeAdrenoPerfProcsAt+r*NativeAdrenoPerfProcWords]==pid;
    return n;
}
int main()
{
    bool fresh;
    const unsigned own=NativeAdrenoPerfProcs-1;
    /* Seven programs get seven rows and keep them. */
    for(uint32_t p=1;p<=own;++p) {submit(p,&fresh);CHECK(fresh);}
    for(uint32_t p=1;p<=own;++p) {submit(p,&fresh);CHECK(!fresh && rows(p)==1);}
    /* The render server goes on; the eighth takes the row unused for longest, with nothing left in it. */
    submit(1,&fresh);
    volatile uint32_t *row=submit(100,&fresh);
    CHECK(fresh && rows(100)==1 && rows(2)==0 && rows(1)==1 && row[6]==1 && row[7]==100 && row[22]==1 && row[53]==1 && row[10]==0);
    /* The last row belongs to nobody and is never given away; the words around the table stay as they are. */
    CHECK(perf[NativeAdrenoPerfProcsAt+own*NativeAdrenoPerfProcWords]==0);
    /* 200 UI restarts and apps: whoever drew within the last seven programs has a row, once, and its sums since it got it are whole. */
    std::mt19937 random(1);
    std::vector<uint32_t> last;std::map<uint32_t,uint32_t> jobs;
    for(unsigned r=0;r<own;++r)for(unsigned i=0;i<NativeAdrenoPerfProcWords;++i)perf[NativeAdrenoPerfProcsAt+r*NativeAdrenoPerfProcWords+i]=0;
    for(unsigned n=0;n<200000;++n) {
        const uint32_t pid=1000+n/1000+random()%9;
        std::vector<uint32_t> order;
        for(uint32_t p:last)if(p!=pid)order.push_back(p);
        const bool known=order.size()!=last.size();
        order.push_back(pid);if(order.size()>own) {jobs.erase(order.front());order.erase(order.begin());}
        last=order;
        volatile uint32_t *q=submit(pid,&fresh);
        CHECK(fresh==!known);
        CHECK(q[6]==++jobs[pid]);
        for(uint32_t p:last)CHECK(rows(p)==1);
    }
    for(uint32_t i=0;i<NativeAdrenoPerfWords;++i)
        if(i<NativeAdrenoPerfProcsAt || i>=NativeAdrenoPerfProcsAt+own*NativeAdrenoPerfProcWords)CHECK(perf[i]==0);
    std::printf("proc rows: ok\n");
    return 0;
}

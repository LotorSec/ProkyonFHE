// Test only. Compare byte streams and guard bytes with the linked stock library.
#include "blake2.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
extern int __real_blake2xb(void *,size_t,const void *,size_t,const void *,size_t);
extern int __wrap_blake2xb(void *,size_t,const void *,size_t,const void *,size_t);
static unsigned char a[8300],b[8300],key[64],input[71];
static void test(size_t size,int shift,size_t n,size_t k) {
    memset(a,0xA7,sizeof(a));memset(b,0xA7,sizeof(b));
    int x=__real_blake2xb(a+shift,size,input,n,key,k);
    int y=__wrap_blake2xb(b+shift,size,input,n,key,k);
    if(x||x!=y||memcmp(a,b,sizeof(a))){fprintf(stderr,"byte comparison failed at %zu/%d\n",size,shift);exit(2);}
}
int main(void){
    for(int r=0;r<4096;r++){
        for(int j=0;j<64;j++)key[j]=(unsigned char)(r*r+j*31+r/5+j*r);
        uint64_t x=(uint64_t)r*UINT64_C(0xa183abe49f74b52d);
        if(r==4095)x=UINT64_MAX;
        memcpy(input,&x,8);
        test(4096,r%64,8,64);
    }
    for(int r=0;r<64;r++){
        test(4095,r,8,64);test(4097,r,8,64);test(4096,r,9,64);
        test(4096,r,8,63);test(8192,r,8,64);test(64,r,0,0);
    }
    printf("Matched 4096 full refills and 384 fallback calls, including unaligned output and guard bytes.\n");
#if defined(__x86_64__) && defined(__GNUC__)
    printf("AVX512F supported = %d\n",!!__builtin_cpu_supports("avx512f"));
#endif
    return 0;
}

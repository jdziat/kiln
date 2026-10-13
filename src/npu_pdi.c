/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_pdi.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

struct words { uint32_t *v; size_t n, cap; };
static uint32_t get32(const unsigned char *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 |
           (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static void put32(unsigned char *p, uint32_t v) {
    for (unsigned i=0;i<4;++i) p[i]=(unsigned char)(v>>(8*i));
}
static int reserve(struct words *b, size_t n) {
    if (n > UINT32_MAX - b->n || n > SIZE_MAX/4 - b->n) return -EOVERFLOW;
    size_t need=b->n+n;
    if (need<=b->cap) return 0;
    size_t cap=need;
    if (cap < 256) cap=256;
    if (b->cap && b->cap<=SIZE_MAX/8 && cap<b->cap*2) cap=b->cap*2;
    void *p=realloc(b->v,cap*4);
    if (!p) return -ENOMEM;
    b->v=p; b->cap=cap; return 0;
}
static void header(struct words *b, uint32_t op, uint32_t n) {
    b->v[b->n++]=op | ((n<255?n:255)<<16);
    if (n>=255) b->v[b->n++]=n;
}
static int append_cdo(struct words *b, const struct amdoss_npu_cdo *c, int verbatim) {
    const unsigned char *p=c->data;
    if (!p || c->size<20 || c->size%4) return -EINVAL;
    uint32_t sum=0;
    for (unsigned i=0;i<5;++i) sum+=get32(p+4*i);
    if (get32(p)!=4 || get32(p+4)!=0x004f4443 || sum!=UINT32_MAX ||
        get32(p+12)!=(c->size-20)/4) return -EINVAL;
    if (get32(p+8)!=0x200) return -ENOTSUP;
    size_t start=b->n, pos=20;
    while (pos<c->size) {
        uint32_t h=get32(p+pos), op=h&0xffff, n=h>>16;
        pos+=4;
        if (n>255) return -EINVAL;
        if (n==255) {
            if (c->size-pos<4) return -EINVAL;
            n=get32(p+pos); pos+=4;
        }
        if (n>(c->size-pos)/4) return -EINVAL;
        const unsigned char *a=p+pos;
        pos+=(size_t)n*4;
        switch (op) {
        case 0x111: break;
        case 0x104: if (n!=1) return -EINVAL; break;
        case 0x103: if (n!=2) return -EINVAL; break;
        case 0x102: if (n!=3) return -EINVAL; break;
        case 0x108:
        case 0x107:
            if (n!=(op==0x108?3u:4u)) return -EINVAL;
            if (!verbatim && !get32(a)) { op-=5; a+=4; --n; }
            break;
        case 0x105:
            if (n<3) return -EINVAL;
            /* NPI has different alignment/splitting rules. This toolchain
             * builds AIE partitions; fail instead of misencoding NPI writes. */
            if (!get32(a) && get32(a+4)>=0xf6000000 &&
                get32(a+4)<0xf8000000) return -ENOTSUP;
            if (get32(a+4)&3) return -EINVAL;
            break;
        default: return -ENOTSUP;
        }
        /* Header, extended length, and up to three NOP padding words. */
        int rc=reserve(b,(size_t)n+5);
        if (rc) return rc;
        if (op==0x105 && !verbatim) {
            /* Alignment restarts at the five-word header of EACH source
             * CDO. Bootgen concatenates the normalized bodies afterwards. */
            size_t payload=5+b->n-start+(n>=255?2:1)+2;
            unsigned pad=(unsigned)(((get32(a+4)>>2)-payload)&3);
            if (pad) {
                header(b,0x111,pad-1);
                for (unsigned i=1;i<pad;++i) b->v[b->n++]=0;
            }
        }
        header(b,op,n);
        for (uint32_t i=0;i<n;++i) b->v[b->n++]=get32(a+(size_t)i*4);
    }
    return 0;
}
static void checksum(uint32_t *p, size_t n) {
    uint32_t s=0;
    for (size_t i=0;i+1<n;++i) s+=p[i];
    if (n) p[n-1]=~s;
}
int amdoss_npu_pdi_build(const struct amdoss_npu_cdo *cdos, size_t count,
                        uint32_t id, uint32_t ext, uint32_t flags, void **out, size_t *out_size) {
    if (out) *out=NULL;
    if (out_size) *out_size=0;
    if (!out || !out_size || !cdos || !count || (flags & ~AMDOSS_NPU_PDI_VERBATIM)) return -EINVAL;
    struct words b={0};
    int rc=0;
    for (size_t i=0;i<count;++i) {
        rc=append_cdo(&b,&cdos[i],flags!=0);
        if (rc) goto done;
    }
    if (b.n>UINT32_MAX-8 || b.n>SIZE_MAX/4-92) { rc=-EOVERFLOW; goto done; }
    size_t raw=b.n+5, padded=(raw+3)&~(size_t)3;
    size_t size=0x150+padded*4;
    unsigned char *result=calloc(1,size);
    if (!result) { rc=-ENOMEM; goto done; }
    uint32_t h[84]={0};
    h[0]=0xdd; h[1]=0x11223344; h[2]=0x55667788; h[3]=0x99aabbcc;
    uint32_t *iht=h+4, *ih=h+36, *ph=h+52;
    iht[0]=0x40000; iht[1]=1; iht[2]=0x24; iht[3]=1; iht[4]=0x34;
    iht[6]=id; iht[10]=0x50504449; iht[11]=0x201020; iht[12]=0x30;
    iht[17]=ext; checksum(iht,32);
    ih[0]=0x34; ih[1]=1; ih[4]=0x5f656961; ih[5]=0x67616d69; ih[6]=0x65;
    ih[8]=0x1c000000; checksum(ih,16);
    ph[0]=ph[2]=(uint32_t)padded; ph[1]=(uint32_t)raw;
    ph[6]=ph[7]=UINT32_MAX; ph[8]=0x54; ph[9]=0x2000006; ph[10]=1;
    checksum(ph,32);
    for (size_t i=0;i<84;++i) put32(result+4*i,h[i]);
    uint32_t ch[5]={4,0x004f4443,0x200,(uint32_t)b.n,0};
    checksum(ch,5);
    for (unsigned i=0;i<5;++i) put32(result+0x150+4*i,ch[i]);
    for (size_t i=0;i<b.n;++i) put32(result+0x164+4*i,b.v[i]);
    *out=result; *out_size=size;
done:
    free(b.v); return rc;
}

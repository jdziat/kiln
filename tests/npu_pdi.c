/* SPDX-License-Identifier: MIT */
#include "amdoss/npu_pdi.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned char *read_file(const char *dir, const char *name, size_t *size) {
    char path[4096]; snprintf(path,sizeof path,"%s/%s",dir,name);
    FILE *f=fopen(path,"rb"); if (!f) { perror(path); return NULL; }
    fseek(f,0,SEEK_END); *size=(size_t)ftell(f); rewind(f);
    unsigned char *p=malloc(*size); if (p && fread(p,1,*size,f)!=*size) { free(p); p=NULL; }
    fclose(f); return p;
}
static uint32_t u32(const unsigned char *p) { return p[0]|p[1]<<8|p[2]<<16|(uint32_t)p[3]<<24; }
static int same(const char *label, void *got, size_t gsize, const unsigned char *want, size_t wsize) {
    int ok=got && gsize==wsize && !memcmp(got,want,wsize);
    if (!ok) fprintf(stderr,"FAIL %s: %zu bytes, expected %zu\n",label,gsize,wsize);
    free(got); return ok;
}
int main(void) {
    const char *dir=getenv("AMDOSS_TEST_FIXTURES_DIR"); if (!dir) dir="tests/fixtures";
    static const char *pdi[]={"npu_attn_pv_bf16.pdi","npu_attn_qk_bf16.pdi","npu_gemm_4096_i8.pdi","npu_llm_matmul_bf16.pdi","npu_rope_bf16.pdi","npu_swiglu.pdi","npu_swiglu_hang.pdi","npu_vector_add.pdi","npu_whole_array_bf16.pdi","npu_whole_array_bf16_rect.pdi","npu_whole_array_i8.pdi"};
    int failures=0;
    for (size_t i=0;i<sizeof pdi/sizeof *pdi;++i) {
        size_t n; unsigned char *ref=read_file(dir,pdi[i],&n);
        if (!ref || n<0x160) { ++failures; free(ref); continue; }
        struct amdoss_npu_cdo c={ref+0x150,20+(size_t)u32(ref+0x15c)*4};
        void *got=NULL; size_t gsize=0;
        int rc=amdoss_npu_pdi_build(&c,1,u32(ref+0x28),u32(ref+0x54),AMDOSS_NPU_PDI_VERBATIM,&got,&gsize);
        if (rc) { fprintf(stderr,"FAIL %s: build returned %d\n",pdi[i],rc); ++failures; }
        else failures+=!same(pdi[i],got,gsize,ref,n);
        free(ref);
    }
    static const char *src[]={"npu_vector_add_cdo/elfs.bin","npu_vector_add_cdo/init.bin","npu_vector_add_cdo/enable.bin"};
    struct amdoss_npu_cdo c[3]; unsigned char *buf[3]={0};
    for (int i=0;i<3;++i) { buf[i]=read_file(dir,src[i],&c[i].size); c[i].data=buf[i]; failures+=!buf[i]; }
    size_t n; unsigned char *ref=read_file(dir,"npu_vector_add.pdi",&n);
    void *got=NULL; size_t gsize=0;
    if (!failures && ref) failures+=amdoss_npu_pdi_build(c,3,0x14ca8093,1,0,&got,&gsize) || !same("source CDOs",got,gsize,ref,n);
    unsigned char bad[24]={4,0,0,0,0x43,0x44,0x4f,0,0,2,0,0,1,0,0,0};
    uint32_t sum=~(4u+0x004f4443u+0x200u+1u); memcpy(bad+16,&sum,4); bad[20]=0x99; bad[21]=1;
    struct amdoss_npu_cdo b={bad,sizeof bad};
    if (amdoss_npu_pdi_build(&b,1,0,0,0,&got,&gsize)!=-ENOTSUP || got) { fprintf(stderr,"FAIL unknown op\n"); ++failures; }
    bad[12]=2;
    if (amdoss_npu_pdi_build(&b,1,0,0,0,&got,&gsize)!=-EINVAL) { fprintf(stderr,"FAIL bad header\n"); ++failures; }
    for (int i=0;i<3;++i) free(buf[i]);
    free(ref);
    if (!failures) puts("PASS: 12 PDIs rebuilt byte-for-byte");
    return failures!=0;
}

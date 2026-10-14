/* SPDX-License-Identifier: MIT */
/* amdoss-npu-pdi: package AIE CDO files into a PDI. */
#include "amdoss/npu_pdi.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int load(const char *path, void **data, size_t *size) {
    FILE *f=fopen(path,"rb");
    if (!f) return -errno;
    if (fseek(f,0,SEEK_END) || (*size=(size_t)ftell(f), fseek(f,0,SEEK_SET))) { fclose(f); return -EIO; }
    if (!*size) { fclose(f); return -EINVAL; }
    *data=malloc(*size);
    if (!*data) { fclose(f); return -ENOMEM; }
    int ok=fread(*data,1,*size,f)==*size;
    fclose(f);
    return ok?0:-EIO;
}
int main(int argc, char **argv) {
    const char *out=NULL;
    int first=1;
    if (argc==2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        printf("usage: %s -o out.pdi elfs.cdo init.cdo enable.cdo...\n",argv[0]);
        return 0;
    }
    if (argc>2 && !strcmp(argv[1],"-o")) { out=argv[2]; first=3; }
    if (!out || first>=argc) {
        fprintf(stderr,"usage: %s -o out.pdi elfs.cdo init.cdo enable.cdo...\n",argv[0]);
        return 2;
    }
    size_t n=(size_t)(argc-first);
    struct amdoss_npu_cdo *c=calloc(n,sizeof *c);
    if (!c) return 1;
    int rc=0;
    for (size_t i=0;i<n;++i) {
        rc=load(argv[first+i],(void **)&c[i].data,&c[i].size);
        if (rc) { fprintf(stderr,"%s: %s\n",argv[first+i],strerror(-rc)); goto done; }
    }
    void *pdi=NULL; size_t size=0;
    rc=amdoss_npu_pdi_build(c,n,0x14ca8093,1,0,&pdi,&size);
    if (rc) { fprintf(stderr,"cannot build PDI: %s\n",strerror(-rc)); goto done; }
    FILE *f=fopen(out,"wb");
    int written=f && fwrite(pdi,1,size,f)==size;
    if (f && fclose(f)) written=0;
    if (!written) { perror(out); remove(out); rc=-EIO; }
    free(pdi);
done:
    for (size_t i=0;i<n;++i) free((void *)c[i].data);
    free(c);
    return rc?1:0;
}

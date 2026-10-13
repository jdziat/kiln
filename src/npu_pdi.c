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

/* ---- decoding ---- */

/* A header block of n words is valid when its last word is the complement
 * of the sum of the others. */
static int checksummed(const unsigned char *p, size_t n) {
    uint32_t s = 0;
    for (size_t i = 0; i + 1 < n; ++i) s += get32(p + 4 * i);
    return n && (uint32_t)~s == get32(p + 4 * (n - 1));
}

/* Validate a CDO v2 file header (version 4, "CDO", v2.0, length, checksum). */
static int cdo_header_ok(const unsigned char *p, size_t size) {
    return size >= 20 && size % 4 == 0 && get32(p) == 4 && get32(p + 4) == 0x004f4443 &&
           get32(p + 8) == 0x200 && get32(p + 12) == (size - 20) / 4 && checksummed(p, 5);
}

int amdoss_npu_cdo_decode(const void *data, size_t size, size_t start,
                          struct amdoss_npu_cdo_op *op) {
    const unsigned char *p = data;
    if (!p || !op || !cdo_header_ok(p, size)) return -EINVAL;
    if (start < 20) start = 20;
    if (start > size || start % 4) return -EINVAL;
    if (start == size) return 1;
    uint32_t h = get32(p + start);
    size_t n = h >> 16, pos = start + 4;
    if (n == 255) {
        if (size - pos < 4) return -EINVAL;
        n = get32(p + pos);
        pos += 4;
    }
    if (n > (size - pos) / 4) return -EINVAL;
    op->offset = start;
    op->op = h & 0xffff;
    op->n = n;
    op->args = n ? p + pos : NULL;
    op->next_offset = pos + n * 4;
    return 0;
}

/* Layout written by amdoss_npu_pdi_build: identification words, the image
 * header table at 0x10 (32 words), the image header at 0x90 (16 words), the
 * partition header at 0xd0 (32 words), and the partition's CDO at 0x150. */
int amdoss_npu_pdi_decode(const void *data, size_t size,
                          struct amdoss_npu_pdi_partition *out) {
    const unsigned char *p = data;
    if (!p || !out || size < 0x150 + 20 || size % 4 || get32(p) != 0xdd) return -EINVAL;
    if (!checksummed(p + 0x10, 32) || !checksummed(p + 0x90, 16) || !checksummed(p + 0xd0, 32))
        return -EINVAL;
    uint32_t partitions = get32(p + 0x14);
    if (!partitions) return -EINVAL;
    if (partitions > 1) return -ENOTSUP;
    size_t raw = get32(p + 0xd4), padded = get32(p + 0xd0);
    if (padded != get32(p + 0xd8) || raw < 5 || padded < raw ||
        padded > (size - 0x150) / 4)
        return -EINVAL;
    if (!cdo_header_ok(p + 0x150, raw * 4)) return -EINVAL;
    out->id = get32(p + 0x28);
    out->extended_id = get32(p + 0x54);
    out->body = p + 0x150;
    out->size = raw * 4;
    return 0;
}


/* ---- ELF images to CDO ----
 * AIE2P tile address: column << 25 | row << 20. In a compute tile, program
 * memory is mapped at 0x20000 and the 64 KiB data memories of the tile and
 * its south, west, north and east neighbours appear at 0x40000, 0x50000,
 * 0x60000 and 0x70000 in the core's view. AIE2P is not checkerboarded, so
 * the west interface is always the adjacent column. */
enum {
    AIE2P_PROGRAM_MEMORY = 0x20000, AIE2P_PROGRAM_SIZE = 16384,
    AIE2P_DATA_BASE = 0x40000, AIE2P_DATA_SIZE = 0x10000,
    AIE2P_CORE_CONTROL = 0x32000, AIE2P_DMA_S2MM0 = 0x1de00,
    AIE2P_DMA_S2MM1 = 0x1de08, AIE2P_DMA_MM2S0 = 0x1de10, AIE2P_DMA_MM2S1 = 0x1de18,
    EM_AIE = 264, PT_LOAD = 1
};
/* Strix (AIE2P) array geometry from XAie's xaie_lite_hwcfg.h: shim row 0,
 * memory tile row 1, compute rows 2-5, eight columns. The driver reports
 * the same 8x6 array (AMDXDNA_QUERY_AIE_METADATA). */
enum { AIE2P_COLUMNS = 8, AIE2P_ROWS = 6, AIE2P_FIRST_CORE_ROW = 2 };

static uint64_t tile_address(unsigned column, unsigned row) {
    return (uint64_t)column << 25 | (uint64_t)row << 20;
}

static int cdo_cmd(struct words *b, uint32_t op, const uint32_t *args, uint32_t n) {
    int rc = reserve(b, (size_t)n + 2);
    if (rc) return rc;
    header(b, op, n);
    for (uint32_t i = 0; i < n; ++i) b->v[b->n++] = args[i];
    return 0;
}

static int mask_write(struct words *b, uint64_t addr, uint32_t mask, uint32_t value) {
    uint32_t a[4] = {(uint32_t)(addr >> 32), (uint32_t)addr, mask, value};
    return cdo_cmd(b, 0x107, a, 4);
}

/* cdo_driver.c places a NOP before each DMA write so that the payload of the
 * DMA command is 16-byte aligned in the CDO file, counting the 20-byte header.
 */
static int dma_write(struct words *b, uint64_t addr, const unsigned char *data, size_t bytes) {
    size_t words = (bytes + 3) / 4;
    if (words > UINT32_MAX - 2) return -EOVERFLOW;
    int rc = reserve(b, words + 8);
    if (rc) return rc;
    size_t hdr = 5 + b->n;
    size_t payload = hdr + (words + 2 >= 255 ? 2 : 1) + 2;
    unsigned pad = (unsigned)((4 - payload % 4) % 4);
    if (pad) {
        header(b, 0x111, pad - 1);
        for (unsigned i = 1; i < pad; ++i) b->v[b->n++] = 0;
    }
    header(b, 0x105, (uint32_t)words + 2);
    b->v[b->n++] = (uint32_t)(addr >> 32);
    b->v[b->n++] = (uint32_t)addr;
    for (size_t i = 0; i < words; ++i) {
        unsigned char w[4] = {0};
        size_t left = bytes - i * 4;
        memcpy(w, data + i * 4, left < 4 ? left : 4);
        b->v[b->n++] = get32(w);
    }
    return 0;
}

static uint16_t get16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }

static int load_segment(struct words *b, unsigned column, unsigned row,
                        uint32_t paddr, const unsigned char *data, size_t filesz, size_t memsz) {
    if (paddr < AIE2P_PROGRAM_SIZE) {
        if (memsz > AIE2P_PROGRAM_SIZE - paddr) return -EFBIG;
        unsigned char *copy = calloc(1, memsz ? memsz : 1);
        if (!copy) return -ENOMEM;
        memcpy(copy, data, filesz);
        int rc = dma_write(b, tile_address(column, row) + AIE2P_PROGRAM_MEMORY + paddr, copy, memsz);
        free(copy);
        return rc;
    }
    if (paddr < AIE2P_DATA_BASE || paddr >= AIE2P_DATA_BASE + 4 * AIE2P_DATA_SIZE ||
        memsz > AIE2P_DATA_BASE + 4 * AIE2P_DATA_SIZE - paddr) return -EINVAL;
    size_t done = 0;
    while (done < memsz) {
        uint32_t addr = paddr + (uint32_t)done;
        unsigned direction = addr / AIE2P_DATA_SIZE, c = column, r = row;
        switch (direction) {
        /* XAie refuses a neighbour that is not a compute tile, so south of
         * the first compute row (the memory tile) and north of the last are
         * errors, as is a west neighbour off the array. */
        case 4: if (r <= AIE2P_FIRST_CORE_ROW) return -EINVAL; --r; break; /* south */
        case 5: if (!c) return -EINVAL; --c; break;                        /* west */
        case 6: if (r + 1 >= AIE2P_ROWS) return -EINVAL; ++r; break;       /* north */
        case 7: break;                                                     /* east is local */
        default: return -EINVAL;
        }
        uint32_t offset = addr & (AIE2P_DATA_SIZE - 1);
        size_t chunk = memsz - done;
        if (chunk > AIE2P_DATA_SIZE - offset) chunk = AIE2P_DATA_SIZE - offset;
        unsigned char *copy = calloc(1, chunk);
        if (!copy) return -ENOMEM;
        if (done < filesz) memcpy(copy, data + done, filesz - done < chunk ? filesz - done : chunk);
        int rc = dma_write(b, tile_address(c, r) + offset, copy, chunk);
        free(copy);
        if (rc) return rc;
        done += chunk;
    }
    return 0;
}

static int load_elf(struct words *b, const struct amdoss_aie2p_elf *e) {
    const unsigned char *p = e->data;
    if (!p || e->size < 52 || memcmp(p, "\177ELF\1\1", 6) || get16(p + 18) != EM_AIE ||
        e->row < AIE2P_FIRST_CORE_ROW || e->row >= AIE2P_ROWS || e->column >= AIE2P_COLUMNS) return -EINVAL;
    uint32_t phoff = get32(p + 28);
    uint16_t phentsize = get16(p + 42), phnum = get16(p + 44);
    if (phentsize < 32 || phoff > e->size || (size_t)phnum * phentsize > e->size - phoff) return -EINVAL;
    uint64_t tile = tile_address(e->column, e->row);
    int rc = mask_write(b, tile + AIE2P_CORE_CONTROL, 1, 0);
    static const uint32_t channels[] = {AIE2P_DMA_MM2S0, AIE2P_DMA_MM2S1, AIE2P_DMA_S2MM0, AIE2P_DMA_S2MM1};
    for (unsigned i = 0; !rc && i < 4; ++i) rc = mask_write(b, tile + channels[i], 2, 2);
    for (unsigned i = 0; !rc && i < phnum; ++i) {
        const unsigned char *ph = p + phoff + (size_t)i * phentsize;
        if (get32(ph) != PT_LOAD) continue;
        uint32_t off = get32(ph + 4), paddr = get32(ph + 12), filesz = get32(ph + 16), memsz = get32(ph + 20);
        if (filesz > memsz || off > e->size || filesz > e->size - off) return -EINVAL;
        if (memsz) rc = load_segment(b, e->column, e->row, paddr, p + off, filesz, memsz);
    }
    for (unsigned i = 0; !rc && i < 4; ++i) rc = mask_write(b, tile + channels[i], 2, 0);
    return rc;
}

int amdoss_aie2p_elfs_cdo(const struct amdoss_aie2p_elf *elfs, size_t count, void **out, size_t *out_size) {
    if (out) *out = NULL;
    if (out_size) *out_size = 0;
    if (!out || !out_size || (!elfs && count)) return -EINVAL;
    struct words b = {0};
    /* MLIR-AIE's CDO generator starts every file with a one-word NOP. */
    int rc = cdo_cmd(&b, 0x111, NULL, 0);
    for (size_t i = 0; !rc && i < count; ++i) rc = load_elf(&b, &elfs[i]);
    if (rc) { free(b.v); return rc; }
    unsigned char *file = malloc(20 + b.n * 4);
    if (!file) { free(b.v); return -ENOMEM; }
    uint32_t h[5] = {4, 0x004f4443, 0x200, (uint32_t)b.n, 0};
    checksum(h, 5);
    for (unsigned i = 0; i < 5; ++i) put32(file + 4 * i, h[i]);
    for (size_t i = 0; i < b.n; ++i) put32(file + 20 + 4 * i, b.v[i]);
    *out = file;
    *out_size = 20 + b.n * 4;
    free(b.v);
    return 0;
}

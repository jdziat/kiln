/* SPDX-License-Identifier: MIT */
/* Cleanroom pinned UAPI definitions for NVIDIA Open GPU Kernel Modules
 * (R580 / R595+, nvidia.ko + nvidia-uvm.ko) and NVIDIA Open GPU Hardware
 * Documentation (Blackwell QMDv5, Ampere/Ada QMDv3, GPFIFO, Copy Engine).
 *
 * Derived from MIT-licensed headers in NVIDIA/open-gpu-kernel-modules and
 * NVIDIA/open-gpu-doc. Targets NVIDIA DGX Spark (GB10, sm_121) as well as
 * Ampere/Ada/Hopper/Blackwell Linux GPUs with zero libcuda.so dependency. */
#ifndef KILN_UAPI_NV_H
#define KILN_UAPI_NV_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- PCI & Architecture Identifiers ------------------------------------ */

#define KILN_NV_PCI_VENDOR_ID         0x10DEu
#define KILN_NV_PCI_DEV_GB10_SPARK    0x2E12u /* NVIDIA GB10 (DGX Spark, sm_121) */

/* ---- Escape / IOCTL Numbers (/dev/nvidiactl, /dev/nvidia*) ------------- */

#define KILN_NV_IOCTL_MAGIC           'F'
#define KILN_NV_IOCTL_BASE            200u

#define KILN_NV_ESC_CARD_INFO         (KILN_NV_IOCTL_BASE + 0u)
#define KILN_NV_ESC_REGISTER_FD       (KILN_NV_IOCTL_BASE + 1u)
#define KILN_NV_ESC_EXPORT_DMABUF_FD  (KILN_NV_IOCTL_BASE + 17u)

#define KILN_NV_ESC_RM_ALLOC_MEMORY   0x27u
#define KILN_NV_ESC_RM_FREE           0x29u
#define KILN_NV_ESC_RM_CONTROL        0x2Au
#define KILN_NV_ESC_RM_ALLOC          0x2Bu
#define KILN_NV_ESC_RM_MAP_MEMORY     0x4Eu
#define KILN_NV_ESC_RM_UNMAP_MEMORY   0x4Fu
#define KILN_NV_ESC_RM_MAP_MEMORY_DMA 0x57u
#define KILN_NV_ESC_RM_UNMAP_MEM_DMA  0x58u

/* ---- UVM IOCTL Numbers (/dev/nvidia-uvm) ------------------------------- */

#define KILN_UVM_INITIALIZE               0x30000001u
#define KILN_UVM_DEINITIALIZE             0x30000002u
#define KILN_UVM_REGISTER_GPU_VASPACE     25u
#define KILN_UVM_UNREGISTER_GPU_VASPACE   26u
#define KILN_UVM_REGISTER_CHANNEL         27u
#define KILN_UVM_UNREGISTER_CHANNEL       28u
#define KILN_UVM_ENABLE_PEER_ACCESS       29u
#define KILN_UVM_DISABLE_PEER_ACCESS      30u
#define KILN_UVM_MAP_EXTERNAL_ALLOCATION  33u
#define KILN_UVM_FREE                     34u
#define KILN_UVM_REGISTER_GPU             37u
#define KILN_UVM_UNREGISTER_GPU           38u
#define KILN_UVM_CREATE_EXTERNAL_RANGE    73u
#define KILN_UVM_MM_INITIALIZE            75u

/* ---- RM Status Codes --------------------------------------------------- */

#define KILN_NV_OK                    0x00000000u
#define KILN_NV_ERR_NO_MEMORY         0x00000051u

/* ---- RM Hardware & Software Object Classes ----------------------------- */

#define KILN_NV01_ROOT                     0x00000000u
#define KILN_NV01_MEMORY_SYSTEM            0x0000003Eu
#define KILN_NV01_MEMORY_USER              0x00000040u
#define KILN_NV01_ROOT_CLIENT              0x00000041u
#define KILN_NV01_MEMORY_VIRTUAL           0x00000070u
#define KILN_NV01_MEMORY_SYSTEM_OS_DESC    0x00000071u
#define KILN_NV01_DEVICE_0                 0x00000080u
#define KILN_NV20_SUBDEVICE_0              0x00002080u
#define KILN_FERMI_CONTEXT_SHARE_A         0x00009067u
#define KILN_FERMI_VASPACE_A               0x000090F1u
#define KILN_KEPLER_CHANNEL_GROUP_A        0x0000A06Cu
#define KILN_TURING_USERMODE_A             0x0000C461u
#define KILN_HOPPER_USERMODE_A             0x0000C661u

/* GPFIFO channel classes */
#define KILN_AMPERE_CHANNEL_GPFIFO_A       0x0000C56Fu
#define KILN_BLACKWELL_CHANNEL_GPFIFO_A    0x0000C96Fu

/* Copy Engine (DMA) classes */
#define KILN_AMPERE_DMA_COPY_A             0x0000C6B5u
#define KILN_AMPERE_DMA_COPY_B             0x0000C7B5u
#define KILN_HOPPER_DMA_COPY_A             0x0000C8B5u
#define KILN_BLACKWELL_DMA_COPY_A          0x0000C9B5u
#define KILN_BLACKWELL_DMA_COPY_B          0x0000CAB5u

/* Compute Engine classes */
#define KILN_AMPERE_COMPUTE_A              0x0000C6C0u
#define KILN_AMPERE_COMPUTE_B              0x0000C7C0u
#define KILN_ADA_COMPUTE_A                 0x0000C9C0u
#define KILN_HOPPER_COMPUTE_A              0x0000CBC0u
#define KILN_BLACKWELL_COMPUTE_A           0x0000CDC0u /* sm_100 */
#define KILN_BLACKWELL_COMPUTE_B           0x0000CEC0u /* sm_120 / sm_121 (GB10) */

/* ---- RM Control Command IDs -------------------------------------------- */

#define KILN_NV0000_CTRL_CMD_SYS_BUILD_VER_V2       0x0000013Eu
#define KILN_NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2     0x00000205u
#define KILN_NV0000_CTRL_CMD_OS_UNIX_GET_EXPORT_OBJECT_INFO 0x00003D08u
#define KILN_NV0000_CTRL_CMD_OS_UNIX_EXPORT_OBJECTS_TO_FD   0x00003D0Bu
#define KILN_NV0000_CTRL_CMD_OS_UNIX_IMPORT_OBJECTS_FROM_FD 0x00003D0Cu
#define KILN_NV0080_CTRL_CMD_GPU_GET_CLASSLIST      0x00800201u
#define KILN_NV2080_CTRL_CMD_GPU_GET_NAME_STRING    0x20800110u
#define KILN_NV2080_CTRL_CMD_GPU_GET_GID_INFO       0x2080014Au
#define KILN_NV2080_CTRL_CMD_THERMAL_SYSTEM_EXEC_V2 0x20800513u
#define KILN_NV2080_CTRL_CMD_CLK_PMUMON_GET_SAMPLES 0x20801037u
#define KILN_NV2080_CTRL_CMD_GR_GET_INFO            0x20801201u
#define KILN_NV2080_CTRL_CMD_FB_GET_INFO_V2         0x20801303u
#define KILN_NV2080_CTRL_CMD_PERF_BOOST             0x2080200Au
#define KILN_NV2080_CTRL_CMD_PERF_GPUMON_UTIL_V2    0x20802096u
#define KILN_NVA06C_CTRL_CMD_GPFIFO_SCHEDULE        0xA06C0101u
#define KILN_NVC36F_CTRL_CMD_GET_WORK_SUBMIT_TOKEN  0xC36F0108u

/* DMA-BUF & UNIX Object Export Constants */
#define KILN_NV_DMABUF_EXPORT_MAX_HANDLES           128u
#define KILN_NV_DMABUF_MAPPING_TYPE_DEFAULT         0u
#define KILN_NV_DMABUF_MAPPING_TYPE_FORCE_PCIE      1u
#define KILN_NV0000_EXPORT_OBJ_METADATA_BYTES       64u
#define KILN_NV0000_EXPORT_OBJ_MAX_OBJECTS          512u
#define KILN_NV0000_IMPORT_OBJ_MAX_OBJECTS          128u
#define KILN_NV0000_IMPORT_OBJ_TYPE_NONE            0u
#define KILN_NV0000_IMPORT_OBJ_TYPE_VIDMEM          1u
#define KILN_NV0000_IMPORT_OBJ_TYPE_SYSMEM          2u
#define KILN_NV0000_IMPORT_OBJ_TYPE_FABRIC          3u

/* Thermal / Clock / Perfmon Telemetry Constants */
#define KILN_NV_THERMAL_API_VER                     1u
#define KILN_NV_THERMAL_API_REV                     0u
#define KILN_NV_THERMAL_OP_GET_SENSOR_READING       0x00001500u
#define KILN_NV_THERMAL_INSTR_MAX_COUNT             32u
#define KILN_NV_PMUMON_RETRIEVAL_LATEST_ONLY        1u
#define KILN_NV_CLK_PMUMON_SAMPLE_COUNT             250u
#define KILN_NV_CLK_PMUMON_SAMPLE_INVALID           0xFFFFFFFFu
#define KILN_NV_GPUMON_SAMPLE_TYPE_PERFMON_UTIL     2u
#define KILN_NV_GPUMON_PERFMON_SAMPLE_COUNT         72u
#define KILN_NV_SUBPROC_NAME_MAX_LENGTH             100u
#define KILN_NV_PERF_BOOST_CMD_CLEAR                0x00000000u
#define KILN_NV_PERF_BOOST_CMD_BOOST_TO_MAX         0x00000002u
#define KILN_NV_PERF_BOOST_CUDA_YES                 (1u << 4)
#define KILN_NV_PERF_BOOST_DURATION_INFINITE        0xFFFFFFFFu

/* GR info indices */
#define KILN_NV_GR_INFO_SHADER_PIPE_COUNT           0x00000007u
#define KILN_NV_GR_INFO_SHADER_PIPE_SUB_COUNT       0x00000009u
#define KILN_NV_GR_INFO_SM_VERSION                  0x0000000Cu
#define KILN_NV_GR_INFO_MAX_WARPS_PER_SM            0x0000000Du
#define KILN_NV_GR_INFO_LITTER_NUM_GPCS             0x00000014u
#define KILN_NV_GR_INFO_LITTER_NUM_TPC_PER_GPC      0x00000017u
#define KILN_NV_GR_INFO_LITTER_NUM_SM_PER_TPC       0x00000020u

/* FB info indices */
#define KILN_NV_FB_INFO_RAM_SIZE                    0x00000007u /* KiB */
#define KILN_NV_FB_INFO_TOTAL_RAM_SIZE              0x00000008u /* KiB */
#define KILN_NV_FB_INFO_HEAP_SIZE                   0x00000009u /* KiB */
#define KILN_NV_FB_INFO_HEAP_FREE                   0x00000016u /* KiB */
#define KILN_NV_FB_INFO_IS_ZERO_FB                  0x00000036u

/* GID flags */
#define KILN_NV2080_GID_FORMAT_BINARY               0x00000002u

/* Engine types */
#define KILN_NV2080_ENGINE_TYPE_GRAPHICS            0x00000001u

/* Limits matching open-gpu-kernel-modules R580/R595 */
#define KILN_NV_MAX_DEVICES                         32u
#define KILN_NV_MAX_SUBDEVICES                      8u
#define KILN_UVM_MAX_GPUS                           (KILN_NV_MAX_DEVICES * 8u)
#define KILN_NV_MAX_CARDS                           64u
#define KILN_NV_BUILD_VER_STR_MAX                   256u
#define KILN_NV_GPU_NAME_MAX                        64u
#define KILN_NV_GPU_GID_MAX                         256u
#define KILN_NV_FB_INFO_MAX_LIST                    128u

/* ---- Allocation & Mapping Flags ---------------------------------------- */

#define KILN_NVOS02_FLAGS_PHYS_NONCONTIG            (0x1u << 4)
#define KILN_NVOS02_FLAGS_COH_CACHED                (0x1u << 12)
#define KILN_NVOS02_FLAGS_MAP_NO_MAP                (0x1u << 30)

#define KILN_NVOS32_TYPE_IMAGE                      0u
#define KILN_NVOS32_TYPE_NOTIFIER                   13u
#define KILN_NVOS32_ATTR_PAGE_SIZE_HUGE             (0x3u << 23)
#define KILN_NVOS32_ATTR_LOCATION_PCI               (0x1u << 25)
#define KILN_NVOS32_ATTR_PHYS_CONTIGUOUS            (0x2u << 27)
#define KILN_NVOS32_ATTR_PHYS_ALLOW_NONCONTIG       (0x3u << 27)
#define KILN_NVOS32_ATTR2_ZBC_PREFER_NO_ZBC         0x1u
#define KILN_NVOS32_ATTR2_GPU_CACHEABLE_YES         (0x1u << 2)
#define KILN_NVOS32_ATTR2_GPU_CACHEABLE_NO          (0x2u << 2)
#define KILN_NVOS32_ATTR2_PAGE_SIZE_HUGE_2MB        (0x1u << 20)
#define KILN_NVOS32_ALLOC_IGNORE_BANK_PLACEMENT     0x00000001u
#define KILN_NVOS32_ALLOC_ALIGNMENT_FORCE           0x00000100u
#define KILN_NVOS32_ALLOC_MEMORY_HANDLE_PROVIDED    0x00004000u
#define KILN_NVOS32_ALLOC_MAP_NOT_REQUIRED          0x00008000u
#define KILN_NVOS32_ALLOC_PERSISTENT_VIDMEM         0x00010000u

#define KILN_NVOS33_FLAGS_CACHE_WRITECOMBINED       (0x2u << 23)

#define KILN_NVOS46_FLAGS_CACHE_SNOOP_ENABLE        (0x1u << 4)
#define KILN_NVOS46_FLAGS_PAGE_SIZE_4KB             (0x1u << 8)
#define KILN_NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE     (0x1u << 15)

#define KILN_NV_VASPACE_FLAG_EXTERNALLY_OWNED       (1u << 3)
#define KILN_NV_VASPACE_FLAG_ENABLE_PAGE_FAULTING   (1u << 6)
#define KILN_NV_CTXSHARE_FLAG_SUBCONTEXT_ASYNC      0x1u

/* ---- RM & UVM IOCTL Parameter Structs ---------------------------------- */

struct kiln_nv_pci_info {
    uint32_t domain;
    uint8_t  bus;
    uint8_t  slot;
    uint8_t  function;
    uint16_t vendor_id;
    uint16_t device_id;
};

struct kiln_nv_ioctl_card_info {
    uint8_t                 valid;
    struct kiln_nv_pci_info pci_info;
    uint32_t                gpu_id;
    uint16_t                interrupt_line;
    uint64_t                reg_address;
    uint64_t                reg_size;
    uint64_t                fb_address;
    uint64_t                fb_size;
    uint32_t                minor_number;
    uint8_t                 dev_name[10];
};

struct kiln_nv_ioctl_register_fd {
    int32_t ctl_fd;
};

struct kiln_nv_ioctl_export_dmabuf_fd {
    int32_t  fd;
    uint32_t hClient;
    uint32_t totalObjects;
    uint32_t numObjects;
    uint32_t index;
    uint32_t _pad0;
    uint64_t totalSize;
    uint8_t  mappingType;
    uint8_t  bAllowMmap;
    uint8_t  _pad1[2];
    uint32_t handles[KILN_NV_DMABUF_EXPORT_MAX_HANDLES];
    uint32_t _pad2;
    uint64_t offsets[KILN_NV_DMABUF_EXPORT_MAX_HANDLES];
    uint64_t sizes[KILN_NV_DMABUF_EXPORT_MAX_HANDLES];
    uint32_t status;
    uint32_t _pad3;
};

struct kiln_nv0000_get_export_obj_info_params {
    int32_t  fd;
    uint32_t deviceInstance;
    uint32_t gpuInstanceId;
    uint16_t maxObjects;
    uint8_t  metadata[KILN_NV0000_EXPORT_OBJ_METADATA_BYTES];
    uint8_t  _pad[2];
};

struct kiln_nv0000_export_objs_to_fd_params {
    int32_t  fd;
    uint32_t hDevice;
    uint16_t maxObjects;
    uint8_t  metadata[KILN_NV0000_EXPORT_OBJ_METADATA_BYTES];
    uint8_t  _pad0[2];
    uint32_t objects[KILN_NV0000_EXPORT_OBJ_MAX_OBJECTS];
    uint16_t numObjects;
    uint16_t index;
};

struct kiln_nv0000_import_objs_from_fd_params {
    int32_t  fd;
    uint32_t hParent;
    uint32_t objects[KILN_NV0000_IMPORT_OBJ_MAX_OBJECTS];
    uint8_t  objectTypes[KILN_NV0000_IMPORT_OBJ_MAX_OBJECTS];
    uint16_t numObjects;
    uint16_t index;
};

struct kiln_nv2080_thermal_instr {
    uint32_t result;
    uint32_t executed;
    uint32_t opcode;
    uint32_t operands[8];
};

struct kiln_nv2080_thermal_execute_v2_params {
    uint32_t clientAPIVersion;
    uint32_t clientAPIRevision;
    uint32_t clientInstructionSizeOf;
    uint32_t executeFlags;
    uint32_t successfulInstructions;
    uint32_t instructionListSize;
    struct kiln_nv2080_thermal_instr instructionList[KILN_NV_THERMAL_INSTR_MAX_COUNT];
};

struct kiln_nv2080_clk_pmumon_sample {
    uint64_t timestamp;
    uint32_t gpcClkFreqKHz;
    uint32_t dramClkFreqKHz;
    uint32_t nvdClkFreqKHz;
    uint32_t activeGpcClkFreqKHz;
};

struct kiln_nv2080_clk_pmumon_get_samples_params {
    uint32_t tailIndex;
    uint32_t sequenceId;
    uint32_t headIndex;
    uint32_t numSamples;
    uint32_t resetCount;
    uint32_t retrievalMode;
    struct kiln_nv2080_clk_pmumon_sample samples[KILN_NV_CLK_PMUMON_SAMPLE_COUNT];
};

struct kiln_nv2080_perf_gpumon_engine_util_sample {
    uint32_t util;
    uint32_t vgpuScale;
    uint32_t procId;
    uint32_t subProcessID;
    char     subProcessName[KILN_NV_SUBPROC_NAME_MAX_LENGTH];
    uint32_t _pad;
    uint64_t pOsPidInfo;
};

struct kiln_nv2080_perf_gpumon_util_sample {
    uint64_t timeStamp;
    struct kiln_nv2080_perf_gpumon_engine_util_sample fb;
    struct kiln_nv2080_perf_gpumon_engine_util_sample gr;
    struct kiln_nv2080_perf_gpumon_engine_util_sample nvenc;
    struct kiln_nv2080_perf_gpumon_engine_util_sample nvdec;
    struct kiln_nv2080_perf_gpumon_engine_util_sample nvjpg;
    struct kiln_nv2080_perf_gpumon_engine_util_sample nvofa;
};

struct kiln_nv2080_perf_gpumon_util_samples_v2_params {
    uint8_t  type;
    uint8_t  _pad0[3];
    uint32_t bufSize;
    uint32_t count;
    uint32_t tracker;
    struct kiln_nv2080_perf_gpumon_util_sample samples[KILN_NV_GPUMON_PERFMON_SAMPLE_COUNT];
};

struct kiln_nvos00_params {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectOld;
    uint32_t status;
};

struct kiln_nvos02_params {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectNew;
    uint32_t hClass;
    uint32_t flags;
    uint32_t _pad0;
    uint64_t pMemory;
    uint64_t limit;
    uint32_t status;
    uint32_t _pad1;
};

struct kiln_nvos02_params_with_fd {
    struct kiln_nvos02_params params;
    int32_t fd;
    int32_t _pad;
};

struct kiln_nvos21_params {
    uint32_t hRoot;
    uint32_t hObjectParent;
    uint32_t hObjectNew;
    uint32_t hClass;
    uint64_t pAllocParms;
    uint32_t paramsSize;
    uint32_t status;
};

struct kiln_nvos33_params {
    uint32_t hClient;
    uint32_t hDevice;
    uint32_t hMemory;
    uint32_t _pad0;
    uint64_t offset;
    uint64_t length;
    uint64_t pLinearAddress;
    uint32_t status;
    uint32_t flags;
};

struct kiln_nvos33_params_with_fd {
    struct kiln_nvos33_params params;
    int32_t fd;
    int32_t _pad;
};

struct kiln_nvos46_params {
    uint32_t hClient;
    uint32_t hDevice;
    uint32_t hDma;
    uint32_t hMemory;
    uint64_t offset;
    uint64_t length;
    uint32_t flags;
    uint32_t flags2;
    uint32_t kindOverride;
    uint32_t _pad0;
    uint64_t dmaOffset;
    uint32_t status;
    uint32_t _pad1;
};

struct kiln_nvos54_params {
    uint32_t hClient;
    uint32_t hObject;
    uint32_t cmd;
    uint32_t flags;
    uint64_t params;
    uint32_t paramsSize;
    uint32_t status;
};

struct kiln_nv0080_alloc_params {
    uint32_t deviceId;
    uint32_t hClientShare;
    uint32_t hTargetClient;
    uint32_t hTargetDevice;
    uint32_t flags;
    uint32_t _pad0;
    uint64_t vaSpaceSize;
    uint64_t vaStartInternal;
    uint64_t vaLimitInternal;
    uint32_t vaMode;
    uint32_t _pad1;
};

struct kiln_nv2080_alloc_params {
    uint32_t subDeviceId;
};

struct kiln_nv_mem_virtual_alloc_params {
    uint64_t offset;
    uint64_t limit;
    uint32_t hVASpace;
    uint32_t _pad;
};

struct kiln_nv_mem_alloc_params {
    uint32_t owner;
    uint32_t type;
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    int32_t  pitch;
    uint32_t attr;
    uint32_t attr2;
    uint32_t format;
    uint32_t comprCovg;
    uint32_t zcullCovg;
    uint32_t _pad0;
    uint64_t rangeLo;
    uint64_t rangeHi;
    uint64_t size;
    uint64_t alignment;
    uint64_t offset;
    uint64_t limit;
    uint64_t address;
    uint32_t ctagOffset;
    uint32_t hVASpace;
    uint32_t internalflags;
    uint32_t tag;
    int32_t  numaNode;
    uint32_t _pad1;
};

struct kiln_nv_vaspace_alloc_params {
    uint32_t index;
    uint32_t flags;
    uint64_t vaSize;
    uint64_t vaStartInternal;
    uint64_t vaLimitInternal;
    uint32_t bigPageSize;
    uint32_t _pad0;
    uint64_t vaBase;
    uint32_t pasid;
    uint32_t _pad1;
};

struct kiln_nv_chan_group_alloc_params {
    uint32_t hObjectError;
    uint32_t hObjectEccError;
    uint32_t hVASpace;
    uint32_t engineType;
    uint8_t  bIsCallingContextVgpuPlugin;
    uint8_t  _pad[3];
};

struct kiln_nv_ctxshare_alloc_params {
    uint32_t hVASpace;
    uint32_t flags;
    uint32_t subctxId;
};

struct kiln_nv_mem_desc_params {
    uint64_t base;
    uint64_t size;
    uint32_t addressSpace;
    uint32_t cacheAttrib;
};

struct kiln_nv_channel_alloc_params {
    uint32_t hObjectError;
    uint32_t hObjectBuffer;
    uint64_t gpFifoOffset;
    uint32_t gpFifoEntries;
    uint32_t flags;
    uint32_t hContextShare;
    uint32_t hVASpace;
    uint32_t hUserdMemory[KILN_NV_MAX_SUBDEVICES];
    uint64_t userdOffset[KILN_NV_MAX_SUBDEVICES];
    uint32_t engineType;
    uint32_t cid;
    uint32_t subDeviceId;
    uint32_t hObjectEccError;
    struct kiln_nv_mem_desc_params instanceMem;
    struct kiln_nv_mem_desc_params userdMem;
    struct kiln_nv_mem_desc_params ramfcMem;
    struct kiln_nv_mem_desc_params mthdbufMem;
    uint32_t hPhysChannelGroup;
    uint32_t internalFlags;
    struct kiln_nv_mem_desc_params errorNotifierMem;
    struct kiln_nv_mem_desc_params eccErrorNotifierMem;
    uint32_t ProcessID;
    uint32_t SubProcessID;
    uint32_t encryptIv[3];
    uint32_t decryptIv[3];
    uint32_t hmacNonce[8];
    uint32_t tpcConfigID;
    uint32_t _pad;
};

/* R610+ (610.x / 615.x / 620.x) inserted hHandleVASpace after hVASpace (+4 B -> 376 B). */
struct kiln_nv_channel_alloc_params_r610 {
    uint32_t hObjectError;
    uint32_t hObjectBuffer;
    uint64_t gpFifoOffset;
    uint32_t gpFifoEntries;
    uint32_t flags;
    uint32_t hContextShare;
    uint32_t hVASpace;
    uint32_t hHandleVASpace;
    uint32_t hUserdMemory[KILN_NV_MAX_SUBDEVICES];
    uint32_t _pad_userd;
    uint64_t userdOffset[KILN_NV_MAX_SUBDEVICES];
    uint32_t engineType;
    uint32_t cid;
    uint32_t subDeviceId;
    uint32_t hObjectEccError;
    struct kiln_nv_mem_desc_params instanceMem;
    struct kiln_nv_mem_desc_params userdMem;
    struct kiln_nv_mem_desc_params ramfcMem;
    struct kiln_nv_mem_desc_params mthdbufMem;
    uint32_t hPhysChannelGroup;
    uint32_t internalFlags;
    struct kiln_nv_mem_desc_params errorNotifierMem;
    struct kiln_nv_mem_desc_params eccErrorNotifierMem;
    uint32_t ProcessID;
    uint32_t SubProcessID;
    uint32_t encryptIv[3];
    uint32_t decryptIv[3];
    uint32_t hmacNonce[8];
    uint32_t tpcConfigID;
    uint32_t _pad;
};

/* RM Control Parameter Structs */

struct kiln_nv0000_build_ver_v2_params {
    char     driverVersionBuffer[KILN_NV_BUILD_VER_STR_MAX];
    char     versionBuffer[KILN_NV_BUILD_VER_STR_MAX];
    char     driverBranch[KILN_NV_BUILD_VER_STR_MAX];
    char     titleBuffer[KILN_NV_BUILD_VER_STR_MAX];
    uint32_t changelistNumber;
    uint32_t officialChangelistNumber;
};

struct kiln_nv0000_gpu_id_info_v2_params {
    uint32_t gpuId;
    uint32_t gpuFlags;
    uint32_t deviceInstance;
    uint32_t subDeviceInstance;
    uint32_t sliStatus;
    uint32_t boardId;
    uint32_t gpuInstance;
    int32_t  numaId;
};

struct kiln_nv0080_classlist_params {
    uint32_t numClasses;
    uint32_t _pad;
    uint64_t classList;
};

struct kiln_nv2080_name_string_params {
    uint32_t gpuNameStringFlags;
    uint8_t  ascii[KILN_NV_GPU_NAME_MAX];
};

struct kiln_nv2080_gid_info_params {
    uint32_t index;
    uint32_t flags;
    uint32_t length;
    uint8_t  data[KILN_NV_GPU_GID_MAX];
};

struct kiln_nv_ctrl_info_entry {
    uint32_t index;
    uint32_t data;
};

struct kiln_nv2080_gr_route_info {
    uint32_t flags;
    uint32_t _pad;
    uint64_t route;
};

struct kiln_nv2080_gr_get_info_params {
    uint32_t                         grInfoListSize;
    uint32_t                         _pad;
    uint64_t                         grInfoList;
    struct kiln_nv2080_gr_route_info grRouteInfo;
};

struct kiln_nv2080_fb_get_info_v2_params {
    uint32_t                       fbInfoListSize;
    struct kiln_nv_ctrl_info_entry fbInfoList[KILN_NV_FB_INFO_MAX_LIST];
};

struct kiln_nv2080_perf_boost_params {
    uint32_t flags;
    uint32_t duration;
};

struct kiln_nva06c_gpfifo_schedule_params {
    uint8_t  bEnable;
    uint8_t  bSkipSubmit;
    uint8_t  bSkipEnable;
};

struct kiln_nvc36f_work_submit_token_params {
    uint32_t workSubmitToken;
};

/* UVM Parameter Structs */

struct kiln_nv_uuid {
    uint8_t uuid[16];
};

struct kiln_uvm_init_params {
    uint64_t flags;
    uint32_t rmStatus;
    uint32_t _pad;
};

struct kiln_uvm_mm_init_params {
    int32_t  uvmFd;
    uint32_t rmStatus;
};

struct kiln_uvm_register_gpu_params {
    struct kiln_nv_uuid gpu_uuid;
    uint8_t             numaEnabled;
    uint8_t             _pad0[3];
    int32_t             numaNodeId;
    int32_t             rmCtrlFd;
    uint32_t            hClient;
    uint32_t            hSmcPartRef;
    uint32_t            rmStatus;
};

struct kiln_uvm_register_gpu_vaspace_params {
    struct kiln_nv_uuid gpuUuid;
    int32_t             rmCtrlFd;
    uint32_t            hClient;
    uint32_t            hVaSpace;
    uint32_t            rmStatus;
};

struct kiln_uvm_register_channel_params {
    struct kiln_nv_uuid gpuUuid;
    int32_t             rmCtrlFd;
    uint32_t            hClient;
    uint32_t            hChannel;
    uint64_t            base;
    uint64_t            length;
    uint32_t            rmStatus;
    uint32_t            _pad;
};

struct kiln_uvm_create_ext_range_params {
    uint64_t base;
    uint64_t length;
    uint32_t rmStatus;
    uint32_t _pad;
};

struct kiln_uvm_gpu_mapping_attrs {
    struct kiln_nv_uuid gpuUuid;
    uint32_t            gpuMappingType;
    uint32_t            gpuCachingType;
    uint32_t            gpuFormatType;
    uint32_t            gpuElementBits;
    uint32_t            gpuCompressionType;
};

struct kiln_uvm_map_ext_alloc_params {
    uint64_t                           base;
    uint64_t                           length;
    uint64_t                           offset;
    struct kiln_uvm_gpu_mapping_attrs  perGpuAttributes[KILN_UVM_MAX_GPUS];
    uint64_t                           gpuAttributesCount;
    int32_t                            rmCtrlFd;
    uint32_t                           hClient;
    uint32_t                           hMemory;
    uint32_t                           rmStatus;
    uint32_t                           _pad;
};

struct kiln_uvm_free_params {
    uint64_t base;
    uint32_t rmStatus;
    uint32_t _pad;
};

struct kiln_uvm_peer_access_params {
    struct kiln_nv_uuid gpuUuidA;
    struct kiln_nv_uuid gpuUuidB;
    uint32_t            rmStatus;
};

struct kiln_uvm_unregister_channel_params {
    uint32_t hClient;
    uint32_t hChannel;
    uint32_t rmStatus;
};

struct kiln_uvm_unregister_gpu_vaspace_params {
    struct kiln_nv_uuid gpuUuid;
    uint32_t            rmStatus;
};

struct kiln_uvm_unregister_gpu_params {
    struct kiln_nv_uuid gpu_uuid;
    uint32_t            rmStatus;
};

/* ---- Hardware Channel / Pushbuffer Methods ----------------------------- */

/* UserD / Doorbell MMIO offsets */
#define KILN_NV_USERD_GPGET_OFF          0x88u
#define KILN_NV_USERD_GPPUT_OFF          0x8Cu
#define KILN_NV_USERMODE_DOORBELL_OFF    0x90u

/* Subchannels */
#define KILN_NV_SUBCH_HOST               0u
#define KILN_NV_SUBCH_COMPUTE            1u
#define KILN_NV_SUBCH_DMA                4u

/* Pushbuffer header: increasing-method packet (type 2) */
#define KILN_NV_METHOD_HDR(subch, mthd, count) \
    ((2u << 28) | (((uint32_t)(count) & 0xFFFu) << 16) | \
     (((uint32_t)(subch) & 0x7u) << 13) | (((uint32_t)(mthd) >> 2) & 0x1FFFu))

/* GPFIFO host methods (NVC56F / NVC96F) */
#define KILN_NV_HOST_NON_STALL_INTR      0x0020u
#define KILN_NV_HOST_SEM_ADDR_LO         0x005Cu
#define KILN_NV_HOST_SEM_EXECUTE         0x006Cu
#define KILN_NV_HOST_SEM_OP_RELEASE      0x1u
#define KILN_NV_HOST_SEM_OP_ACQ_GEQ      0x3u
#define KILN_NV_HOST_SEM_RELEASE_WFI     (1u << 20)
#define KILN_NV_HOST_SEM_PAYLOAD_64BIT   (1u << 24)
#define KILN_NV_HOST_SEM_RELEASE_TS      (1u << 25)

/* Compute methods (NVC6C0 / NVCDC0 / NVCEC0) */
#define KILN_NV_COMP_SET_OBJECT                  0x0000u
#define KILN_NV_COMP_WAIT_FOR_IDLE               0x0110u
#define KILN_NV_COMP_INV_SHADER_CACHES           0x021Cu
#define KILN_NV_COMP_SET_SHARED_MEM_WINDOW_A     0x02A0u
#define KILN_NV_COMP_SEND_PCAS_A                 0x02B4u
#define KILN_NV_COMP_SEND_SIGNALING_PCAS2_B      0x02C0u
#define KILN_NV_COMP_SET_LOCAL_MEM_NON_THROT_A   0x02E4u
#define KILN_NV_COMP_SET_LOCAL_MEM_A             0x0790u
#define KILN_NV_COMP_SET_LOCAL_MEM_WINDOW_A      0x07B0u
#define KILN_NV_COMP_INV_SHADER_CACHES_NO_WFI    0x1698u

#define KILN_NV_PCAS2_ACTION_PREFETCH_SCHEDULE   0x00000009u
#define KILN_NV_INV_CACHES_ALL                   ((1u << 0) | (1u << 4) | (1u << 12))

/* Copy Engine DMA methods (NVC6B5 / NVC9B5 / NVCAB5) */
#define KILN_NV_DMA_SET_SEMAPHORE_A              0x0240u
#define KILN_NV_DMA_LAUNCH_DMA                   0x0300u
#define KILN_NV_DMA_OFFSET_IN_UPPER              0x0400u
#define KILN_NV_DMA_LINE_LENGTH_IN               0x0418u
#define KILN_NV_DMA_SET_REMAP_CONST_A            0x0700u
#define KILN_NV_DMA_SET_REMAP_COMPONENTS         0x0708u

#define KILN_NV_DMA_TRANSFER_PIPELINED           0x1u
#define KILN_NV_DMA_TRANSFER_NON_PIPELINED       0x2u
#define KILN_NV_DMA_FLUSH_ENABLE                 (1u << 2)
#define KILN_NV_DMA_SEM_RELEASE_ONE_WORD         (1u << 3)
#define KILN_NV_DMA_SRC_PITCH                    (1u << 7)
#define KILN_NV_DMA_DST_PITCH                    (1u << 8)
#define KILN_NV_DMA_REMAP_ENABLE                 (1u << 10)

/* ---- QMD Sizes & Constant Buffer Layouts ------------------------------- */

#define KILN_NV_QMDV3_BYTES              256u /* 0x100 (Ampere / Ada) */
#define KILN_NV_QMDV5_BYTES              384u /* 0x180 (Blackwell sm_100/sm_120/sm_121) */
#define KILN_NV_QMD_ALIGN                256u
#define KILN_NV_CBUF_ALIGN               256u
#define KILN_NV_BLACKWELL_CBUF0_DWORDS   224u /* driver param block entries on sm >= 100 */
#define KILN_NV_AMPERE_CBUF0_DWORDS      12u
#define KILN_NV_SHARED_MEM_WINDOW        0x0000729400000000ULL
#define KILN_NV_LOCAL_MEM_WINDOW         0x0000729300000000ULL

#ifdef __cplusplus
}
#endif
#endif /* KILN_UAPI_NV_H */

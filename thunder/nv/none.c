// What this PC doesn't have, politely declined: NVSwitch, encrypted computing, laptops, other people's phones.
#define NV_ENABLE_REGISTRY 1
#include "ours.h"
#define NV_DEFINE_REGISTRY_KEY_TABLE
#include "nv-reg.h"
#define NO NV_ERR_NOT_SUPPORTED
NV_STATUS os_registry_init(void) { return NV_OK; }

NV_STATUS nv_acpi_ddc_method(nv_state_t *a, void *b, NvU32 *c, NvBool d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS nv_acpi_dod_method(nv_state_t *a, NvU32 *b, NvU32 *c) { (void)a; (void)b; (void)c; return NO; }
NV_STATUS nv_acpi_dsm_method(nv_state_t *a, NvU8 *b, NvU32 c, NvBool d, NvU32 e, void *f, NvU16 g, NvU32 *h, void *i, NvU16 *j) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; return NO; }
NV_STATUS nv_acpi_get_powersource(NvU32 *a) { (void)a; return NO; }
NvBool nv_acpi_is_battery_present(void) { return NV_FALSE; }
void nv_acpi_methods_init(NvU32 *a) { *a = 0; }
void nv_acpi_methods_uninit(void) {}
NV_STATUS nv_acpi_mux_method(nv_state_t *a, NvU32 *b, NvU32 c, const char *d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS nv_acpi_rom_method(nv_state_t *a, NvU32 *b, NvU32 *c) { (void)a; (void)b; (void)c; return NO; }
NV_STATUS nv_acquire_fabric_mgmt_cap(int a, int *b) { (void)a; (void)b; return NO; }
void nv_acquire_mmap_lock(nv_state_t *a) { (void)a; }
void nv_release_mmap_lock(nv_state_t *a) { (void)a; }
NvBool nv_get_all_mappings_revoked_locked(nv_state_t *a) { (void)a; return NV_FALSE; }
void nv_set_safe_to_mmap_locked(nv_state_t *a, NvBool b) { (void)a; (void)b; }
NV_STATUS nv_revoke_gpu_mappings(nv_state_t *a) { (void)a; return NO; }
NV_STATUS nv_alias_pages(nv_state_t *a, NvU32 b, NvU32 c, NvU32 d, NvU64 e, NvU64 *f, void **g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return NO; }
void nv_allow_runtime_suspend(nv_state_t *a) { (void)a; }
void nv_disallow_runtime_suspend(nv_state_t *a) { (void)a; }
void nv_audio_dynamic_power(nv_state_t *a) { (void)a; }
void nv_control_soc_irqs(nv_state_t *a, NvBool b) { (void)a; (void)b; }
void nv_dma_cache_invalidate(nv_dma_device_t *a, void *b) { (void)a; (void)b; }
void nv_dma_enable_nvlink(nv_dma_device_t *a) { (void)a; }
NV_STATUS nv_dma_import_dma_buf(nv_dma_device_t *a, struct dma_buf *b, NvU32 *c, struct sg_table **d, nv_dma_buf_t **e) { (void)a; (void)b; (void)c; (void)d; (void)e; return NO; }
NV_STATUS nv_dma_import_from_fd(nv_dma_device_t *a, NvS32 b, NvU32 *c, struct sg_table **d, nv_dma_buf_t **e) { (void)a; (void)b; (void)c; (void)d; (void)e; return NO; }
NV_STATUS nv_dma_import_sgt(nv_dma_device_t *a, struct sg_table *b, struct drm_gem_object *c) { (void)a; (void)b; (void)c; return NO; }
void nv_dma_release_dma_buf(nv_dma_buf_t *a) { (void)a; }
void nv_dma_release_sgt(struct sg_table *a, struct drm_gem_object *b) { (void)a; (void)b; }
NV_STATUS nv_dma_map_mmio(nv_dma_device_t *a, NvU64 b, NvU64 *c) { (void)a; (void)b; (void)c; return NV_OK; }
void nv_dma_unmap_mmio(nv_dma_device_t *a, NvU64 b, NvU64 c) { (void)a; (void)b; (void)c; }
NV_STATUS nv_dma_map_peer(nv_dma_device_t *a, nv_dma_device_t *b, NvU8 c, NvU64 d, NvU64 *e) { (void)a; (void)b; (void)c; (void)d; (void)e; return NO; }
void nv_dma_unmap_peer(nv_dma_device_t *a, NvU64 b, NvU64 c) { (void)a; (void)b; (void)c; }
NvBool nv_dynamic_power_available(nv_state_t *a) { (void)a; return NV_FALSE; }
void nv_flush_coherent_cpu_cache_range(nv_state_t *a, NvU64 b, NvU64 c) { (void)a; (void)b; (void)c; }
NvU32 nv_get_dev_minor(nv_state_t *a) { return a == &g_ctl ? 255 : 0; }
nv_state_t *nv_get_ctl_state(void) { return &g_ctl; }
nv_state_t *nv_get_adapter_state(NvU32 d, NvU8 b, NvU8 s) { nv_pci_info_t *p = &g_card.nv.pci_info; return g_card.nv.regs && p->domain == d && p->bus == b && p->slot == s ? &g_card.nv : 0; }
NV_STATUS nv_get_device_memory_config(nv_state_t *a, NvU64 *b, NvU64 *c, NvU64 *d, NvU32 *e, NvS32 *f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return NO; }
void nv_get_disp_smmu_stream_ids(nv_state_t *a, NvU32 *b, NvU32 *c) { (void)a; *b = *c = 0; }
NV_STATUS nv_get_egm_info(nv_state_t *a, NvU64 *b, NvU64 *c, NvS32 *d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS nv_get_ibmnpu_relaxed_ordering_mode(nv_state_t *a, NvBool *b) { (void)a; (void)b; return NO; }
void nv_wait_for_ibmnpu_rsync(nv_state_t *a) { (void)a; }
NvU32 nv_get_os_type(void) { return OS_TYPE_LINUX; }      // the programs it serves are the ones made for that
void nv_get_updated_emu_seg(NvU32 *a, NvU32 *b) { (void)a; (void)b; }
void *nv_i2c_add_adapter(nv_state_t *a, NvU32 b) { (void)a; (void)b; return 0; }
void nv_i2c_del_adapter(nv_state_t *a, void *b) { (void)a; (void)b; }
void nv_idle_holdoff(nv_state_t *a) { (void)a; }
NV_STATUS nv_indicate_idle(nv_state_t *a) { (void)a; return NV_OK; }
NV_STATUS nv_indicate_not_idle(nv_state_t *a) { (void)a; return NV_OK; }
NvBool nv_is_chassis_notebook(void) { return NV_FALSE; }
NvBool nv_is_gpu_accessible(nv_state_t *a) { return a->regs && a->regs->map && a->regs->map[0] != ~0u; }
NvBool nv_match_gpu_os_info(nv_state_t *a, void *b) { return a->os_state == b; }
NV_STATUS nv_pci_trigger_recovery(nv_state_t *a) { (void)a; return NO; }
NvBool nv_platform_supports_s0ix(void) { return NV_FALSE; }
NvBool nv_s2idle_pm_configured(void) { return NV_FALSE; }
NV_STATUS nv_register_peer_io_mem(nv_state_t *a, NvU64 *b, NvU64 c, void **d) { (void)a; (void)b; (void)c; (void)d; return NO; }
void nv_unregister_peer_io_mem(nv_state_t *a, void *b) { (void)a; (void)b; }
NV_STATUS nv_register_phys_pages(nv_state_t *a, NvU64 *b, NvU64 c, NvU32 d, void **e) { (void)a; (void)b; (void)c; (void)d; (void)e; return NO; }
void nv_unregister_phys_pages(nv_state_t *a, void *b) { (void)a; (void)b; }
NV_STATUS nv_register_sgt(nv_state_t *a, NvU64 *b, NvU64 c, NvU32 d, void **e, struct sg_table *f, void *g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return NO; }
void nv_unregister_sgt(nv_state_t *a, struct sg_table **b, void **c, void *d) { (void)a; (void)b; (void)c; (void)d; }
void nv_schedule_uvm_isr(nv_state_t *a) { (void)a; }
NV_STATUS nv_set_primary_vga_status(nv_state_t *a) { a->primary_vga = NV_TRUE; return NV_OK; }

void os_add_record_for_crashLog(void *a, NvU32 b) { (void)a; (void)b; }
void os_delete_record_for_crashLog(void *a) { (void)a; }
NV_STATUS os_alloc_pages_node(NvS32 a, NvU32 b, NvU32 c, NvU64 *d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS os_call_vgpu_vfio(void *a, NvU32 b) { (void)a; (void)b; return NO; }
void os_close_file(void *a) { (void)a; }
NV_STATUS os_open_temporary_file(void **a) { (void)a; return NO; }
NV_STATUS os_read_file(void *a, NvU8 *b, NvU64 c, NvU64 d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS os_write_file(void *a, NvU8 *b, NvU64 c, NvU64 d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NvU32 os_count_tail_pages(NvU64 a) { (void)a; return 1; }
NV_STATUS os_get_page(NvU64 a) { (void)a; return NO; }
NV_STATUS os_put_page(NvU64 a) { (void)a; return NO; }
NvU32 os_get_page_refcount(NvU64 a) { (void)a; return 0; }
NV_STATUS os_enable_pci_req_atomics(void *a, enum os_pci_req_atomics_type b) { (void)a; (void)b; return NO; }
NV_STATUS os_flush_cpu_cache_all(void) { return NO; }
NV_STATUS os_flush_user_cache(void) { return NO; }
NV_STATUS os_get_acpi_rsdp_from_uefi(NvU32 *a) { (void)a; return NO; }
NvU32 os_get_grid_csp_support(void) { return 0; }
NvBool os_is_grid_supported(void) { return NV_FALSE; }
NvBool os_is_nvswitch_present(void) { return NV_FALSE; }
NvBool os_is_vgx_hyper(void) { return NV_FALSE; }
NV_STATUS os_inject_vgx_msi(NvU16 a, NvU64 b, NvU32 c) { (void)a; (void)b; (void)c; return NO; }
NV_STATUS os_get_numa_node_memory_usage(NvS32 a, NvU64 *b, NvU64 *c) { (void)a; (void)b; (void)c; return NO; }
NV_STATUS os_numa_add_gpu_memory(void *a, NvU64 b, NvU64 c, NvU32 *d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS os_numa_remove_gpu_memory(void *a, NvU64 b, NvU64 c, NvU32 d) { (void)a; (void)b; (void)c; (void)d; return NO; }
NV_STATUS os_numa_memblock_size(NvU64 *a) { (void)a; return NO; }
NV_STATUS os_offline_page_at_address(NvU64 a) { (void)a; return NO; }
NvS32 os_imex_channel_count(void) { return 0; }
NvS32 os_imex_channel_get(NvU64 a) { (void)a; return -1; }
NV_STATUS os_lookup_user_io_memory(void *a, NvU64 b, NvU64 **c) { (void)a; (void)b; (void)c; return NV_ERR_INVALID_ADDRESS; }
nv_cap_t *os_nv_cap_create_dir_entry(nv_cap_t *a, const char *b, int c) { (void)a; (void)b; (void)c; return 0; }
nv_cap_t *os_nv_cap_create_file_entry(nv_cap_t *a, const char *b, int c) { (void)a; (void)b; (void)c; return 0; }
void os_nv_cap_destroy_entry(nv_cap_t *a) { (void)a; }
int os_nv_cap_validate_and_dup_fd(const nv_cap_t *a, int b) { (void)a; (void)b; return -1; }
void os_nv_cap_close_fd(int a) { (void)a; }

// NVLink's own little library
void *nvlink_malloc(NvLength n) { return km(n); }
void nvlink_free(void *p) { kmf(p); }
void *nvlink_memcpy(void *d, const void *s, NvLength n) { return memcpy(d, s, n); }
void *nvlink_memset(void *d, int c, NvLength n) { return memset(d, c, n); }
int nvlink_strcmp(const char *a, const char *b) { return strcmp(a, b); }
char *nvlink_strcpy(char *d, const char *s) { return os_string_copy(d, s); }
NvLength nvlink_strlen(const char *s) { return strlen(s); }
void nvlink_assert(int c) { (void)c; }
void nvlink_sleep(unsigned int ms) { nap_us(ms * 1000ull); }
void *nvlink_allocLock(void) { return os_alloc_semaphore(1); }
void nvlink_acquireLock(void *l) { gate_down(l, 1); }
void nvlink_releaseLock(void *l) { gate_up(l); }
void nvlink_freeLock(void *l) { kmf(l); }
NvBool nvlink_is_admin(void) { return os_is_administrator(); }
NvBool nvlink_is_fabric_manager(void *a) { (void)a; return NV_FALSE; }
int nvlink_acquire_fabric_mgmt_cap(void *a, NvU64 b) { (void)a; (void)b; return -1; }
NvU64 nvlink_get_platform_time(void) { return now_ns(); }

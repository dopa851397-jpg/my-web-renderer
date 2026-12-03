# tools/codegen/buildflags — buildflags header flag values

Each `*.txt` is a **response file** for the upstream `write_buildflag_header.py`
scripts (shell-word format: `--flags NAME=VALUE ...`; `true`/`false` are
canonicalized to `1`/`0` by the script itself). MW drives them through
`tools/codegen/mw_buildflags.json` — the GN templates that upstream used
(`build/buildflag_header.gni`, `src/partition_alloc/buildflag_header.gni`) are
build infrastructure and are deliberately **not** ported; this registry is the
neutral description of each invocation.

**Configuration encoded here:** host x64 / Linux / GCC / release (no
sanitizers, no CFI, no component build, not official, not Android/ChromeOS/
macOS/Windows). Values are traced to their upstream GN expressions evaluated
for that configuration (sources, read-only, at chromium@`1de57fa1972`):
`base/BUILD.gn`, `base/allocator/partition_allocator/BUILD.gn`,
`base/allocator/partition_allocator/partition_alloc.gni`,
`base/allocator/partition_allocator/src/partition_alloc/BUILD.gn`.
Values marked **host choice** depend on GN args whose declarations live in
build-infra `.gni` files not fetched; the chosen value is a consistent
release-configuration value and does not affect compilation correctness
(they gate runtime behavior), but they are the first place to look if a
future target misbehaves at runtime.

When a real Windows/MSVC build lands (MW-6), a second value table per
generator will be registered with `is_win` expressions — the registry schema
already supports per-generator args; no engine change is needed.

## debugging.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `DCHECK_IS_CONFIGURABLE` | `$dcheck_is_configurable` | sanitizer-only => false |
| `ENABLE_PROFILING` | `$enable_profiling` | release => false |
| `CAN_UNWIND_WITH_FRAME_POINTERS` | `$can_unwind_with_frame_pointers` | host choice, release |
| `UNSAFE_DEVELOPER_BUILD` | `$is_unsafe_developer_build` | => false |
| `CAN_UNWIND_WITH_CFI_TABLE` | `$can_unwind_with_cfi_table` | is_cfi=false |
| `EXCLUDE_UNWIND_TABLES` | `$exclude_unwind_tables` | => false |
| `ENABLE_GDBINIT_WARNING` | `is_debug && (strip_absolute_paths_from_debug_symbols || use_custom_libcxx)` | is_debug=false |
| `ENABLE_LLDBINIT_WARNING` | `is_debug && ... && is_mac` | is_debug=false, is_mac=false |
| `EXPENSIVE_DCHECKS_ARE_ON` | `$enable_expensive_dchecks` | release => false |
| `EXPENSIVE_TEST_LOGIC_IS_ON` | `= $enable_expensive_dchecks` | release => false |
| `ENABLE_STACK_TRACE_LINE_NUMBERS` | `!print_unsymbolized_stack_traces && $enable_stack_trace_line_numbers` | symbol_level=0 => false |
| `ENABLE_COMMANDLINE_SEQUENCE_CHECKS` | `(is_debug || dcheck_always_on) && !is_android` | => false |
| `ENABLE_ALLOCATION_STACK_TRACE_RECORDER` | `$build_allocation_stack_trace_recorder` | => false |
| `ENABLE_ALLOCATION_TRACE_RECORDER_FULL_REPORTING` | `$build_allocation_trace_recorder_full_reporting` | => false |
| `PRINT_UNSYMBOLIZED_STACK_TRACES` | `$print_unsymbolized_stack_traces` | => false |
| `ENABLE_CHECK_ELISION_WARNING` | `$enable_check_elision_warning` | host choice, release |

## fuzzing.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `USE_FUZZING_ENGINE` | `$use_fuzzing_engine` | => false |

## tracing.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `USE_PERFETTO_TRACE_PROCESSOR` | `$use_perfetto_trace_processor` | host choice; revisit when tracing compiles |
| `OPTIONAL_TRACE_EVENTS_ENABLED` | `$optional_trace_events_enabled` | => false |

## sanitizer.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `IS_ASAN` | `$is_{a}/$using_sanitizer` | unsanitized host build |
| `IS_HWASAN` | `$is_{a}/$using_sanitizer` | unsanitized host build |
| `IS_UBSAN` | `$is_{a}/$using_sanitizer` | unsanitized host build |
| `IS_UBSAN_SECURITY` | `$is_{a}/$using_sanitizer` | unsanitized host build |
| `USING_SANITIZER` | `$using_sanitizer` | unsanitized host build |

## cfi.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `CFI_CAST_CHECK` | `is_cfi && ...` | is_cfi=false |
| `CFI_DIAG` | `is_cfi && ...` | is_cfi=false |
| `CFI_ICALL_CHECK` | `is_cfi && ...` | is_cfi=false |
| `CFI_ENFORCEMENT_TRAP` | `is_cfi && ...` | is_cfi=false |
| `CFI_ENFORCEMENT_DIAGNOSTIC` | `is_cfi && ...` | is_cfi=false |

## clang_profiling.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `CLANG_PROFILING` | `$use_clang_profiling` | => false |
| `CLANG_PROFILING_INSIDE_SANDBOX` | `$use_clang_profiling_inside_sandbox` | => false |
| `USE_CLANG_COVERAGE` | `$use_clang_coverage` | => false |

## synchronization.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `ENABLE_MUTEX_PRIORITY_INHERITANCE` | `$enable_mutex_priority_inheritance` | host choice (futex PI is Android/Fuchsia-oriented) |

## protected_memory.txt

| FLAG | upstream GN expression | value rationale |
|---|---|---|
| `PROTECTED_MEMORY_ENABLED` | `!is_component_build && is_clang && (is_win || is_linux || is_android || is_mac)` | GCC host build: is_clang=false => false |

## partition_alloc.txt

| FLAG | upstream GN expression | value |
|---|---|---|
| `ENABLE_USER_SPACE_ZERO_SEGMENT` | `has_64_bit_pointers && use_partition_alloc_as_malloc && (mac|win|chromeos|linux|android)` | true |
| `USER_SPACE_ZERO_SEGMENT_SIZE_MB` | `constant 4097 (4GB+1MB)` | 4097 |
| `BACKUP_REF_PTR_EXTRA_OOB_CHECKS` | `enable_backup_ref_ptr_support && use_raw_ptr_backup_ref_impl` | true |
| `BACKUP_REF_PTR_POISON_OOB_PTR` | `false && extra_oob_checks && has_64_bit_pointers` | false |
| `CAN_UNWIND_WITH_FRAME_POINTERS` | `defined(can_unwind_with_frame_pointers) && value` | false (host choice) |
| `CHECKED_SPAN` | `!(sanitizers) && use_partition_alloc && has_64_bit_pointers` | true |
| `CHECKED_SPAN_HAS_METADATA_SUPPORT` | `use_checked_span && enable_backup_ref_ptr_support` | true |
| `DCHECKS_ARE_ON` | `partition_alloc_dchecks_are_on (= dcheck_always_on)` | false |
| `DCHECK_IS_CONFIGURABLE` | `defined(dcheck_is_configurable) && value` | false |
| `ENABLE_AUTO_PARTITIONING` | `constant declare false` | false |
| `ENABLE_BACKUP_REF_PTR_FEATURE_FLAG` | `BRP support && use_raw_ptr_backup_ref_impl` | true |
| `ENABLE_BACKUP_REF_PTR_INSTANCE_TRACER` | `constant false` | false |
| `ENABLE_BACKUP_REF_PTR_SLOW_CHECKS` | `default && BRP support (test-only default)` | false |
| `ENABLE_BACKUP_REF_PTR_SUPPORT` | `use_partition_alloc && enable_backup_ref_ptr_support_default` | true (desktop default) |
| `ENABLE_BRP_FOR_UNPROTECTED_IN_RELEASE_RAW_PTR` | `partition_alloc_is_debug || dcheck_always_on` | false |
| `ENABLE_DANGLING_RAW_PTR_CHECKS` | `default && BRP support && impl (desktop default)` | true |
| `ENABLE_DANGLING_RAW_PTR_FEATURE_FLAG` | `= enable_dangling_raw_ptr_checks` | true |
| `ENABLE_GWP_ASAN_SUPPORT` | `= enable_backup_ref_ptr_support` | true |
| `ENABLE_PARTITION_LOCK_REENTRANCY_CHECK` | `constant declare false` | false |
| `ENABLE_PARTITION_LOCK_PRIORITY_INHERITANCE` | `is_android && (x64||arm64)` | false |
| `ENABLE_PKEYS` | `(is_linux||is_chromeos) && current_cpu=="x64" && !is_cronet_build` | true |
| `ENABLE_POINTER_ARITHMETIC_TRAIT_CHECK` | `constant declare true` | true |
| `ENABLE_POINTER_COMPRESSION` | `enable_pointer_compression_support && has_64_bit_pointers` | false (host choice) |
| `ENABLE_POINTER_SUBTRACTION_CHECK` | `constant declare false` | false |
| `ENABLE_SYSTEM_FREE_FALLBACK` | `partition_alloc_enable_system_free_fallback_default` | false (Android-oriented) |
| `MOVE_METADATA_OUT_OF_GIGACAGE_FOR_64_BITS_POINTERS` | `has_64_bit_pointers && !is_ios` | true |
| `ENABLE_MOVE_METADATA_OUT_OF_GIGACAGE_TRIAL` | `= move_metadata_outside_gigacage` | true |
| `ENABLE_THREAD_ISOLATION` | `= enable_pkeys` | true |
| `EXPENSIVE_DCHECKS_ARE_ON` | `defined(enable_expensive_dchecks) && value` | false |
| `FORCE_DISABLE_BACKUP_REF_PTR_FEATURE` | `enable_backup_ref_ptr_support && false` | false |
| `FORCE_ENABLE_RAW_PTR_EXCLUSION` | `constant declare false` | false |
| `FORWARD_THROUGH_MALLOC` | `sanitizer-shim path` | false |
| `HAS_64_BIT_POINTERS` | `current_cpu=="x64"` | true |
| `HAS_MEMORY_TAGGING` | `arm64 && is_clang && !sanitizers && (linux||android)` | false |
| `IS_ANDROID` | `is_android` | false |
| `IS_CHROMEOS` | `is_chromeos` | false |
| `IS_COMPONENT_BUILD` | `is_component_build` | false |
| `IS_DEBUG` | `partition_alloc_is_debug` | false |
| `IS_HWASAN` | `is_hwasan` | false |
| `MEMORY_TOOL_REPLACES_ALLOCATOR` | `memory_tool_replaces_allocator (sanitizers)` | false |
| `OFFICIAL` | `partition_alloc_is_official_build` | false |
| `RAW_PTR_ZERO_ON_CONSTRUCT` | `raw_ptr_zero_on_construct_default (recommended)` | true |
| `RAW_PTR_ZERO_ON_DESTRUCT` | `raw_ptr_zero_on_destruct_default (recommended)` | true |
| `RAW_PTR_ZERO_ON_MOVE` | `raw_ptr_zero_on_move_default (recommended)` | true |
| `REALLOC_GROWTH_FACTOR_MITIGATION` | `constant declare false` | false |
| `REMOVE_UNPROTECTED_IN_RELEASE_TRAIT` | `constant declare false` | false |
| `RECORD_ALLOC_INFO` | `constant false` | false |
| `SHIM_SUPPORTS_ALLOC_TOKEN` | `default && PA-E && is_clang && !component` | false (GCC host) |
| `SHIM_SUPPORTS_SIZED_DEALLOC` | `use_allocator_shim && default` | true (glibc x64) |
| `SMALLER_PARTITION_COOKIE` | `constant declare false` | false |
| `STACK_SCAN_SUPPORTED` | `current_cpu=="x64" || ...` | true |
| `USE_ALLOCATOR_SHIM` | `use_allocator_shim_default && is_clang_or_gcc` | true |
| `USE_ASAN_BACKUP_REF_PTR` | `build_with_chromium && is_asan && ...` | false |
| `USE_ASAN_BACKUP_REF_PTR_V2` | `is_asan && ...` | false |
| `USE_FULL_MTE` | `arm MTE` | false |
| `USE_LARGE_EMPTY_SLOT_SPAN_RING` | `constant true in partition_alloc.gni` | true |
| `USE_PARTITION_ALLOC` | `use_partition_alloc_default && is_clang_or_gcc` | true |
| `USE_PARTITION_ALLOC_AS_MALLOC` | `PA && shim && default (desktop PA-E)` | true |
| `USE_PARTITION_COOKIE` | `use_partition_cookie && (is_debug || expensive_dchecks)` | false |
| `USE_RAW_PTR_ASAN_UNOWNED_IMPL` | `constant false` | false |
| `USE_RAW_PTR_BACKUP_REF_IMPL` | `= enable_backup_ref_ptr_support` | true |
| `USE_RAW_PTR_HOOKABLE_IMPL` | `= use_asan_backup_ref_ptr` | false |

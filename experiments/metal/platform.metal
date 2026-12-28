// 线程组内每 32 线程对应一字位图。主机在创建流水线时检查执行宽度。
#define GPU_FN inline
#define GPU_KERNEL kernel
#define GPU_DEVICE device
#define GPU_PRIVATE thread
#define GPU_LOCAL threadgroup
#define GPU_SHARED threadgroup
#define GPU_CONST constant constexpr
#define GPU_BUFFER(n) [[buffer(n)]]
#define GPU_VALUE(type,name,n) constant type &name [[buffer(n)]]
#define GPU_IDS , uint3 group [[threadgroup_position_in_grid]], uint laneId [[thread_index_in_threadgroup]]
#define GPU_GRID group
#define GPU_LANE laneId
using namespace mapgpu;
inline void barrier() {
    threadgroup_barrier(mem_flags::mem_threadgroup);
}
inline int int_popcount(U n) {
    return int(popcount(n));
}
inline U ballot(bool flag, int lane) {
    return simd_sum(U(flag) << (lane & 31));
}
inline int firstBit(U bits) {
    return int(ctz(bits));
}
inline void add(threadgroup atomic_int *value, int n) {
    atomic_fetch_add_explicit(value, n, memory_order_relaxed);
}
inline int load(threadgroup atomic_int *value) {
    return atomic_load_explicit(value, memory_order_relaxed);
}
inline void store(threadgroup atomic_int *value, int n) {
    atomic_store_explicit(value, n, memory_order_relaxed);
}
inline void lower(threadgroup atomic_int *value, int n) {
    atomic_fetch_min_explicit(value, n, memory_order_relaxed);
}

inline void syncAll() {
    threadgroup_barrier(mem_flags::mem_device | mem_flags::mem_threadgroup);
}
inline void syncLanes() { simdgroup_barrier(mem_flags::mem_threadgroup); }
inline int prefixSum(int n, int) { return simd_prefix_inclusive_sum(n); }
inline int broadcastLane(int value, int index) { return simd_shuffle(value, index); }
inline int fetchMin(threadgroup atomic_int *p, int v) { return atomic_fetch_min_explicit(p, v, memory_order_relaxed); }
inline int fetchMax(threadgroup atomic_int *p, int v) { return atomic_fetch_max_explicit(p, v, memory_order_relaxed); }
inline void addGlobal(device int *p, int v) { atomic_fetch_add_explicit((device atomic_int *)p, v, memory_order_relaxed); }

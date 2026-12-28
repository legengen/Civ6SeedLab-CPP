// CUDA 的线程组和共享指针不需要 MSL 的地址空间限定符。
#define GPU_FN __device__ inline
#define GPU_KERNEL extern "C" __global__
#define GPU_DEVICE
#define GPU_PRIVATE
#define GPU_LOCAL
#define GPU_SHARED __shared__
#define GPU_CONST constexpr
#define GPU_BUFFER(n)
#define GPU_VALUE(type, name, n) type name
#define GPU_IDS
#define GPU_GRID blockIdx
#define GPU_LANE threadIdx.x
#define GPU_CUDA 1
using namespace mapgpu;
using atomic_int = int;
GPU_FN void barrier() {
    __syncthreads();
}
GPU_FN void syncAll() {
    __syncthreads();
}
GPU_FN void syncLanes() {
    __syncwarp();
}
GPU_FN int int_popcount(U n) {
    return __popc(n);
}
GPU_FN U ballot(bool flag, int) {
    return __ballot_sync(0xffffffffu, flag);
}
GPU_FN int firstBit(U bits) {
    return __ffs(bits) - 1;
}
GPU_FN void add(int *p, int v) {
    atomicAdd(p, v);
}
GPU_FN void addGlobal(int *p, int v) {
    atomicAdd(p, v);
}
GPU_FN int load(int *p) {
    return *static_cast<volatile int *>(p);
}
GPU_FN void store(int *p, int v) {
    *static_cast<volatile int *>(p) = v;
}
GPU_FN void lower(int *p, int v) {
    atomicMin(p, v);
}
GPU_FN int fetchMin(int *p, int v) {
    return atomicMin(p, v);
}
GPU_FN int fetchMax(int *p, int v) {
    return atomicMax(p, v);
}
GPU_FN int broadcastLane(int v, int index) {
    return __shfl_sync(0xffffffffu, v, index);
}
GPU_FN int prefixSum(int n, int lane) {
#pragma unroll
    for (int delta = 1; delta < 32; delta *= 2) {
        int prior = __shfl_up_sync(0xffffffffu, n, delta);
        if (lane >= delta) n += prior;
    }
    return n;
}

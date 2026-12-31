// What a runner's engine may be asked to have.
export module okbc.wasm:features;

export namespace okbc::wasm {

// Beyond the core, threads and SIMD. Each one a module uses is said in its custom section under
// `needs`; without it what it would do is computed, exactly.
struct Features {
    bool relaxed_simd{
        false};  // `relaxed_madd`, for an engine whose fused multiply-add rounds once: "fused-madd"
    bool wide_arithmetic{false};  // `i64.mul_wide_s/u`: "wide-arithmetic"
};

}  // namespace okbc::wasm

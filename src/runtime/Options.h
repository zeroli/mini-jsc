// 引擎可调参数（对应 JSC 的 runtime/Options.h，那里有几百个 --useXXX / --thresholdXXX 开关）。
#pragma once

namespace JSC {

struct Options {
    // ---- 分层编译（第 15 步起）----
    // 执行计数器：每次函数入口加 entryWeight，每次循环回边加 loopWeight，
    // 计数达到阈值就升级到下一层（JSC: thresholdForJITAfterWarmUp / thresholdForOptimizeAfterWarmUp ...）
    bool useJIT = true;    // Baseline JIT（第 16 步）
    bool useDFG = true;    // DFG 优化编译器（第 17 步）
    bool useFTL = true;    // FTL 优化编译器（第 18 步）
    int entryWeight = 15;
    int loopWeight = 1;
    int baselineThreshold = 500;
    int dfgThreshold = 2000;
    int ftlThreshold = 10000;
    // 一个优化 CodeBlock 的 OSR exit 次数超过它就被丢弃（jettison），回到 Baseline 重新收集剖析信息
    int maxOSRExits = 10;
    // 打印/记录分层事件（教学用，结果写进 VM::tierUpLog）
    bool logTierUp = false;
};

}  // namespace JSC

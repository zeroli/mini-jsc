// mini-jsc 命令行 shell（对应 JSC 的 jsc 工具）。
//
// 用法：mjsc [选项] [文件.js ...]     不给文件时进入交互式 REPL
//   -e <代码>          直接执行一段代码
//   --dump-bytecode    执行后打印所有存活 CodeBlock 的字节码
//   --dump-profile     打印值剖析、执行计数等信息
//   --dump-jit         打印各函数当前的 JIT 层级与优化代码（DFG/FTL 图）
//   --log-tier-up      打印分层升级 / OSR entry / OSR exit 事件
//   --no-jit / --no-dfg / --no-ftl    关闭对应层级
//   --no-generational  关闭分代 GC（总是 Full GC）
//   --gc-stats         打印 GC 统计
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "bytecode/CodeBlock.h"
#include "jit/JITCode.h"
#include "parser/Lexer.h"
#include "runtime/Operations.h"
#include "runtime/VM.h"

using namespace JSC;

namespace {

struct ShellOptions {
    bool dumpBytecode = false, dumpProfile = false, dumpJIT = false, gcStats = false;
};

// 执行一段源码；出错时打印错误并返回 false
bool run(VM& vm, const std::string& src, bool printResult) {
    try {
        JSValue v = vm.evaluate(src);
        if (printResult) std::cout << toString(vm, v) << "\n";
        return true;
    } catch (const SyntaxError& e) {
        std::cerr << "SyntaxError: " << e.what() << "\n";
    } catch (const JSException&) {
        std::cerr << "Uncaught " << toString(vm, vm.exception) << "\n";
        vm.exception = JSValue();
    }
    return false;
}

void dumpCodeBlocks(VM& vm, const ShellOptions& o) {
    std::vector<CodeBlock*> blocks;
    vm.heap.forEachLiveCell([&](JSCell* c) {
        if (c->classInfo() == &CodeBlock::s_info) blocks.push_back(static_cast<CodeBlock*>(c));
    });
    for (CodeBlock* cb : blocks) {
        std::cout << "==== " << cb->name() << " [" << jitTypeName(cb->jitType()) << "] ====\n";
        if (o.dumpBytecode) std::cout << dumpBytecode(cb->unlinked());
        if (o.dumpProfile) std::cout << cb->dumpProfile();
        if (o.dumpJIT) {
            if (cb->baselineCode()) std::cout << cb->baselineCode()->dump() << "\n";
            if (cb->optimizedCode()) std::cout << cb->optimizedCode()->dump() << "\n";
        }
    }
}

bool readFile(const std::string& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::stringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    if (out.compare(0, 3, "\xEF\xBB\xBF") == 0) out.erase(0, 3);  // 跳过 UTF-8 BOM
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    VM vm;
    ShellOptions so;
    std::vector<std::pair<bool, std::string>> inputs;  // (是否为文件, 文件名或代码)
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--dump-bytecode") so.dumpBytecode = true;
        else if (a == "--dump-profile") so.dumpProfile = true;
        else if (a == "--dump-jit") so.dumpJIT = true;
        else if (a == "--gc-stats") so.gcStats = true;
        else if (a == "--log-tier-up") vm.options.logTierUp = true;
        else if (a == "--no-jit") vm.options.useJIT = false;
        else if (a == "--no-dfg") vm.options.useDFG = false;
        else if (a == "--no-ftl") vm.options.useFTL = false;
        else if (a == "--no-generational") vm.heap.generational = false;
        else if (a == "-e" && i + 1 < argc) inputs.emplace_back(false, argv[++i]);
        else if (a == "-h" || a == "--help") {
            std::cout << "usage: mjsc [--dump-bytecode] [--dump-profile] [--dump-jit] [--log-tier-up]\n"
                         "            [--no-jit] [--no-dfg] [--no-ftl] [--no-generational] [--gc-stats]\n"
                         "            [-e code] [file.js ...]\n";
            return 0;
        } else inputs.emplace_back(true, a);
    }

    bool ok = true;
    if (inputs.empty()) {
        // REPL：逐行执行，打印完成值
        std::string line;
        std::cout << ">>> " << std::flush;
        while (std::getline(std::cin, line)) {
            if (!line.empty()) run(vm, line, true);
            std::cout << ">>> " << std::flush;
        }
        std::cout << "\n";
    } else {
        for (auto& in : inputs) {
            std::string src = in.second;
            if (in.first && !readFile(in.second, src)) {
                std::cerr << "cannot open " << in.second << "\n";
                return 2;
            }
            ok = run(vm, src, !in.first) && ok;
        }
    }

    if (vm.options.logTierUp)
        for (auto& m : vm.tierUpLog) std::cout << "[tier] " << m << "\n";
    if (so.dumpBytecode || so.dumpProfile || so.dumpJIT) dumpCodeBlocks(vm, so);
    if (so.gcStats) {
        auto& s = vm.heap.stats();
        std::cout << "[gc] full=" << s.fullCollections << " eden=" << s.edenCollections
                  << " freedCells=" << s.freedCellsTotal << " blocks=" << s.blockCount << "\n";
    }
    return ok ? 0 : 1;
}

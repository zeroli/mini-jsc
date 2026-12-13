#include "bytecode/ValueProfile.h"

#include "runtime/JSCell.h"

namespace JSC {

SpeculatedType speculationFromValue(JSValue v) {
    if (v.isInt32()) return SpecInt32;
    if (v.isNumber()) return SpecDouble;
    if (v.isBoolean()) return SpecBoolean;
    if (v.isUndefinedOrNull()) return SpecOther;
    if (v.isCell()) {
        switch (v.asCell()->type()) {
        case JSType::String: return SpecString;
        case JSType::Array: return SpecArray;
        case JSType::Function: return SpecFunction;
        case JSType::Object:
        case JSType::Error: return SpecObjectOther;
        default: return SpecCellOther;
        }
    }
    return SpecNone;
}

std::string speculationToString(SpeculatedType t) {
    if (t == SpecNone) return "None";
    static const char* names[] = {"Int32", "Double", "Boolean", "Other", "String",
                                  "Array", "Function", "Object", "Cell"};
    std::string s;
    for (int i = 0; i < 9; ++i) {
        if (t & (1 << i)) {
            if (!s.empty()) s += "|";
            s += names[i];
        }
    }
    return s;
}

}  // namespace JSC

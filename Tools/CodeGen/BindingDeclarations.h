#pragma once

namespace bindemit
{
    struct ClassCollector
    {
        std::vector<std::string> const* wanted = nullptr;
        std::set<unsigned> declarationLines;
        bool selectedRecords = false;
        std::vector<InterfaceShape>* sink = nullptr;
    };

    struct CtorProbe
    {
        bool hasPublicDefaultCtor = false;
        bool hasPureVirtual = false;
        // 任意用户声明的构造函数（含拷贝/移动）。为假且非抽象 ⇒ 默认构造是**隐式公开**的。
        bool hasAnyCtor = false;
    };

    CXChildVisitResult collectCtorProbe(CXCursor cursor, CXCursor, CXClientData data)
    {
        auto* probe = static_cast<CtorProbe*>(data);
        const CXCursorKind kind = clang_getCursorKind(cursor);
        if (kind == CXCursor_CXXMethod && clang_CXXMethod_isPureVirtual(cursor) != 0u)
        {
            probe->hasPureVirtual = true;
        }
        if (kind == CXCursor_Constructor)
        {
            probe->hasAnyCtor = true;
        }
        if (kind == CXCursor_Constructor &&
            clang_CXXConstructor_isDefaultConstructor(cursor) != 0u &&
            clang_getCXXAccessSpecifier(cursor) == CX_CXXPublic &&
            clang_CXXMethod_isDeleted(cursor) == 0u)
        {
            probe->hasPublicDefaultCtor = true;
        }
        return CXChildVisit_Continue;
    }

    struct MethodCollector
    {
        std::vector<MethodSignature>* sink = nullptr;
    };

    bool hasMethodNamed(std::vector<MethodSignature> const& methods, MethodSignature const& candidate)
    {
        for (MethodSignature const& method : methods)
        {
            if (method.name != candidate.name || method.params.size() != candidate.params.size())
            {
                continue;
            }
            bool sameTypes = true;
            for (std::size_t i = 0; i < method.params.size(); ++i)
            {
                if (method.params[i].first != candidate.params[i].first)
                {
                    sameTypes = false;
                    break;
                }
            }
            if (sameTypes)
            {
                return true;
            }
        }
        return false;
    }
    // Accept a self-return projection only for the declaring record itself. A reference
    // to another object of that type is not a fluent call. Keep the runtime check even
    // for a proven body: a virtual override can return a different instance.
    bool hasBindingAnnotation(CXCursor cursor, const char* name)
    {
        struct Annotation { const char* name; bool found; } search{name, false};
        clang_visitChildren(cursor, [](CXCursor child, CXCursor, CXClientData data) {
            auto& target = *static_cast<Annotation*>(data);
            if (clang_getCursorKind(child) == CXCursor_AnnotateAttr &&
                toStd(clang_getCursorSpelling(child)) == target.name)
            {
                target.found = true;
                return CXChildVisit_Break;
            }
            return CXChildVisit_Continue;
        }, &search);
        return search.found;
    }

    bool returnsCurrentObject(CXCursor method)
    {
        CXCursor definition = clang_getCursorDefinition(method);
        if (clang_Cursor_isNull(definition)) return false;
        struct Proof { bool seen = false, valid = true; } proof;
        clang_visitChildren(definition, [](CXCursor child, CXCursor, CXClientData data) {
            auto& result = *static_cast<Proof*>(data);
            const auto kind = clang_getCursorKind(child);
            if (kind == CXCursor_LambdaExpr || kind == CXCursor_ClassDecl || kind == CXCursor_StructDecl)
                return CXChildVisit_Continue;
            if (kind != CXCursor_ReturnStmt) return CXChildVisit_Recurse;
            result.seen = true;
            CXTranslationUnit tu = clang_Cursor_getTranslationUnit(child);
            CXToken* tokens = nullptr;
            unsigned count = 0;
            clang_tokenize(tu, clang_getCursorExtent(child), &tokens, &count);
            std::string expression;
            for (unsigned i = 0; i < count; ++i)
                if (clang_getTokenKind(tokens[i]) != CXToken_Comment)
                    expression += toStd(clang_getTokenSpelling(tu, tokens[i]));
            clang_disposeTokens(tu, tokens, count);
            // Deliberately conservative: indirect calls and macros need a contract.
            result.valid = expression == "return*this" || expression == "return(*this)";
            return result.valid ? CXChildVisit_Continue : CXChildVisit_Break;
        }, &proof);
        return proof.seen && proof.valid;
    }

    void collectReferenceContract(CXCursor cursor, MethodSignature& method)
    {
        const bool declared = hasBindingAnnotation(cursor, "ca.bind.self");
        auto type = clang_getCanonicalType(clang_getCursorResultType(cursor));
        if (type.kind == CXType_LValueReference || type.kind == CXType_RValueReference)
        {
            const auto target = clang_getTypeDeclaration(clang_getPointeeType(type));
            const auto owner = clang_getCursorSemanticParent(cursor);
            if (clang_equalCursors(clang_getCanonicalCursor(target), clang_getCanonicalCursor(owner)))
            {
                method.returnsSelfRef = type.kind == CXType_LValueReference && !method.isStatic &&
                                        (declared || returnsCurrentObject(cursor));
                method.invalidSelf = !method.returnsSelfRef;
                return;
            }
            // A different namespace can contain another record with the same short name.
            if (!clang_Cursor_isNull(target) && toStd(clang_getCursorSpelling(target)) ==
                                                  toStd(clang_getCursorSpelling(owner)))
                method.invalidSelf = true;
        }
        if (declared) method.invalidSelf = true;
    }


    // Defaults are source expressions, not ABI arguments. Retain token spellings for
    // diagnostics; semantic identity uses canonical parameter types only.
    std::string parameterDefault(CXCursor argument)
    {
        CXTranslationUnit tu = clang_Cursor_getTranslationUnit(argument);
        CXToken* tokens = nullptr;
        unsigned count = 0;
        clang_tokenize(tu, clang_getCursorExtent(argument), &tokens, &count);
        bool started = false;
        std::string text;
        for (unsigned i = 0; i < count; ++i)
        {
            if (clang_getTokenKind(tokens[i]) == CXToken_Comment) continue;
            std::string token = toStd(clang_getTokenSpelling(tu, tokens[i]));
            if (started) text += (text.empty() ? "" : " ") + token;
            else started = token == "=";
        }
        clang_disposeTokens(tu, tokens, count);
        return text;
    }

    void collectOrigin(CXCursor cursor, MethodSignature& method)
    {
        CXFile file = nullptr;
        unsigned line = 0, col = 0;
        clang_getSpellingLocation(clang_getCursorLocation(cursor), &file, &line, &col, nullptr);
        std::string source = file ? toStd(clang_getFileName(file)) : "";
        method.location = source.substr(source.find_last_of("/\\") + 1) + ":" +
                          std::to_string(line) + ":" + std::to_string(col);
        switch (clang_Type_getCXXRefQualifier(clang_getCursorType(cursor)))
        {
        case CXRefQualifier_LValue: method.refQualifier = " &"; break;
        case CXRefQualifier_RValue: method.refQualifier = " &&"; break;
        default: break;
        }
    }


    CXChildVisitResult collectMethods(CXCursor cursor, CXCursor, CXClientData data)
    {
        auto* collector = static_cast<MethodCollector*>(data);
        const CXCursorKind kind = clang_getCursorKind(cursor);
        // 本批（任务 2.2）：公开成员函数**不再限定纯虚** —— 非纯虚 virtual 与非虚公开方法都要进表。
        // 仍然不采的三类：非 public（父类 private/protected）、静态成员（任务 2.3 才接）、
        // 成员函数模板（libclang 报 FunctionTemplate；① 类，由 CA_BIND_SKIP 排除或生成期拒绝）。
        const bool isTemplate = kind == CXCursor_FunctionTemplate;
        if (!isTemplate && kind != CXCursor_CXXMethod)
        {
            return CXChildVisit_Continue;
        }
        const CX_CXXAccessSpecifier access = clang_getCXXAccessSpecifier(cursor);
        // 结构体的默认访问级是 public，libclang 对"没写访问标号"的成员给 Invalid —— 放行，
        // 由下面的类种类判定并不参与（这里只挡显式 private/protected）。
        if (access == CX_CXXPrivate || access == CX_CXXProtected)
        {
            return CXChildVisit_Continue;
        }
        MethodSignature method;
        method.name = toStd(clang_getCursorSpelling(cursor));
        if (method.name.empty() || method.name[0] == '~')
        {
            return CXChildVisit_Continue;
        }
        method.isTemplate = isTemplate;
        method.isStatic = clang_CXXMethod_isStatic(cursor) != 0u;
        collectOrigin(cursor, method);
        collectReferenceContract(cursor, method);
        if (isTemplate)
        {
            // FunctionTemplate 游标上取不到"函数类型"（Clang 报 Invalid），但可以从子游标读到
            // 模板参数名与形参声明 —— 显式实例化声明（D9）要按名替换成具体类型。
            if (hasMethodNamed(*collector->sink, method))
            {
                return CXChildVisit_Continue;
            }
            struct TemplateShape
            {
                MethodSignature* method = nullptr;
            } templateShape{ &method };
            clang_visitChildren(
                cursor,
                [](CXCursor child, CXCursor, CXClientData data) {
                    auto* shape = static_cast<TemplateShape*>(data);
                    const CXCursorKind childKind = clang_getCursorKind(child);
                    if (childKind == CXCursor_TemplateTypeParameter)
                    {
                        shape->method->templateParams.push_back(toStd(clang_getCursorSpelling(child)));
                    }
                    else if (childKind == CXCursor_ParmDecl)
                    {
                        const CXType childType = clang_getCursorType(child);
                        shape->method->defaults.push_back(parameterDefault(child));
                        shape->method->params.emplace_back(toStd(clang_getTypeSpelling(childType)),
                                                           toStd(clang_getCursorSpelling(child)));
                        shape->method->paramCanonicalSpellings.push_back(
                            toStd(clang_getTypeSpelling(clang_getCanonicalType(childType))));
                        shape->method->paramKinds.push_back(
                            static_cast<int>(clang_getCanonicalType(childType).kind));
                    }
                    return CXChildVisit_Continue;
                },
                &templateShape);
            const CXType templateResult = clang_getCursorResultType(cursor);
            if (templateResult.kind != CXType_Invalid)
            {
                method.returnSpelling = toStd(clang_getTypeSpelling(templateResult));
                method.returnCanonicalSpelling =
                    toStd(clang_getTypeSpelling(clang_getCanonicalType(templateResult)));
                method.returnKind = static_cast<int>(clang_getCanonicalType(templateResult).kind);
            }
            collector->sink->push_back(std::move(method));
            return CXChildVisit_Continue;
        }
        method.isPure = clang_CXXMethod_isPureVirtual(cursor) != 0u;
        method.isVirtual = clang_CXXMethod_isVirtual(cursor) != 0u;
        method.isConst = clang_CXXMethod_isConst(cursor) != 0u;

        const CXType functionType = clang_getCursorType(cursor);
        const CXType resultType = clang_getResultType(functionType);
        method.returnSpelling = toStd(clang_getTypeSpelling(resultType));
        method.returnCanonicalSpelling = toStd(clang_getTypeSpelling(clang_getCanonicalType(resultType)));
        method.returnKind = static_cast<int>(clang_getCanonicalType(resultType).kind);

        const int count = clang_Cursor_getNumArguments(cursor);
        for (int index = 0; index < count; ++index)
        {
            const CXCursor argument = clang_Cursor_getArgument(cursor, static_cast<unsigned>(index));
            const CXType argumentCXType = clang_getCursorType(argument);
            const std::string argumentType = toStd(clang_getTypeSpelling(argumentCXType));
            const std::string argumentName = toStd(clang_getCursorSpelling(argument));
            method.defaults.push_back(parameterDefault(argument));
            method.params.emplace_back(argumentType, argumentName);
            struct IndexTag { MethodSignature& method; std::string param; } tag{method, argumentName};
            clang_visitChildren(argument, [](CXCursor child, CXCursor, CXClientData data) {
                if (clang_getCursorKind(child) != CXCursor_AnnotateAttr) return CXChildVisit_Continue;
                auto text = toStd(clang_getCursorSpelling(child));
                const std::string prefix = "ca.bind.index:";
                if (!hasPrefix(text, prefix.c_str())) return CXChildVisit_Continue;
                auto& [target, param] = *static_cast<IndexTag*>(data);
                const auto comma = text.find(',', prefix.size());
                if (comma == std::string::npos || !target.indexParam.empty() || param.empty())
                    target.indexParam = "<invalid>";
                else
                {
                    target.indexParam = param;
                    target.indexCount = text.substr(prefix.size(), comma - prefix.size());
                    target.indexError = text.substr(comma + 1);
                }
                return CXChildVisit_Continue;
            }, &tag);
            if (hasBindingAnnotation(argument, "ca.bind.require_copy"))
            {
                const bool valid = method.requiredCopyParam.empty() && !argumentName.empty() &&
                                   clang_getCanonicalType(argumentCXType).kind == CXType_Bool;
                method.requiredCopyParam = valid ? argumentName : "<invalid>";
            }
            method.paramCanonicalSpellings.push_back(
                toStd(clang_getTypeSpelling(clang_getCanonicalType(argumentCXType))));
            method.paramKinds.push_back(static_cast<int>(clang_getCanonicalType(argumentCXType).kind));
        }
        // Preserve known fixed-width typedefs. Unknown aliases to primitives
        // must enter the scalar path before mirror discovery and both emitters.
        auto resolveAlias = [](std::string& spelling, const std::string& canonical) {
            if (!isScalarType(spelling) && isScalarType(canonical)) spelling = canonical;
        };
        resolveAlias(method.returnSpelling, method.returnCanonicalSpelling);
        for (size_t i = 0; i < method.params.size(); ++i)
            resolveAlias(method.params[i].first, method.paramCanonicalSpellings[i]);
        // 前向声明与定义会被访问两次：同名同参的方法只收一次（此时形参已填好）
        if (hasMethodNamed(*collector->sink, method))
        {
            return CXChildVisit_Continue;
        }
        collector->sink->push_back(std::move(method));
        return CXChildVisit_Continue;
    }


    CXChildVisitResult collectClasses(CXCursor cursor, CXCursor, CXClientData data)
    {
        auto* collector = static_cast<ClassCollector*>(data);
        if (clang_getCursorKind(cursor) == CXCursor_ClassDecl || clang_getCursorKind(cursor) == CXCursor_StructDecl ||
            (collector->selectedRecords && clang_getCursorKind(cursor) == CXCursor_UnionDecl))
        {
            // 前向声明也会走这个 visitor：它不是定义、拿不到方法，先把它收下会让后面真正的定义
            // 被下面的"只收一次"挡掉。实测：`IWindowSystem` 前面有一句 `class IWindowSystem;`
            // 前向声明，结果 `[接口] IWindowSystem → 0 条`、产物一个都没出。
            if (clang_isCursorDefinition(cursor) == 0)
            {
                return CXChildVisit_Recurse;
            }
            const std::string name = toStd(clang_getCursorSpelling(cursor));
            // 带命名空间的完整拼写（thunk 里 static_cast 要用它；只写短名在命名空间里编不过）。
            // libclang 的类型拼写在这里只给短名，所以自己沿"语义父"把命名空间串起来。
            std::string qualified;
            {
                std::string prefix;
                for (CXCursor parent = clang_getCursorSemanticParent(cursor);
                     !clang_Cursor_isNull(parent) &&
                     clang_getCursorKind(parent) == CXCursor_Namespace;
                     parent = clang_getCursorSemanticParent(parent))
                {
                    prefix = toStd(clang_getCursorSpelling(parent)) + "::" + prefix;
                }
                qualified = prefix + name;
            }
            unsigned line = 0;
            auto location = clang_getCursorLocation(cursor);
            clang_getExpansionLocation(location, nullptr, &line, nullptr, nullptr);
            if (!collector->selectedRecords && (!clang_Location_isFromMainFile(location) || !collector->declarationLines.count(line)))
                return CXChildVisit_Recurse;
            for (std::string const& wanted : *collector->wanted)
            {
                if ((collector->selectedRecords ? qualified : name) == wanted)
                {
                    // 同一**完整限定名**可能被访问多次（前向声明 + 定义）：只收一次。
                    // 本批 1.1：同短名不同命名空间是两个不同的接口，都必须收下 —— 否则映射后
                    // 碰撞夹具永远看不到冲突的一方，判据恒绿。
                    bool alreadyCollected = false;
                    for (InterfaceShape const& existing : *collector->sink)
                    {
                        if (existing.qualifiedName == qualified)
                        {
                            alreadyCollected = true;
                            break;
                        }
                    }
                    if (alreadyCollected)
                    {
                        return CXChildVisit_Recurse;
                    }
                    InterfaceShape shape;
                    shape.declarationLine = line;
                    shape.name = name;
                    shape.qualifiedName = qualified;
                    MethodCollector methods;
                    methods.sink = &shape.methods;
                    clang_visitChildren(cursor, collectMethods, &methods);
                    CtorProbe probe;
                    clang_visitChildren(cursor, collectCtorProbe, &probe);
                    shape.hasPublicDefaultCtor = probe.hasPublicDefaultCtor;
                    // 隐式公开默认构造（真实形状：`GPUGraph` 的 public 段没有任何构造函数声明）：
                    // 语言规定它存在且公开，但 libclang **不会为隐式构造生成 Constructor 游标** ——
                    // 只看游标会漏掉 `<类>_Create` 槽（实测 3.1 对账把 `CreateGraph` 判成"无等价物"）。
                    if (!probe.hasPublicDefaultCtor && !probe.hasAnyCtor)
                    {
                        shape.hasPublicDefaultCtor = true;
                    }
                    shape.isAbstract = probe.hasPureVirtual;
                    collector->sink->push_back(std::move(shape));
                    break;
                }
            }
            return CXChildVisit_Recurse;
        }
        return CXChildVisit_Recurse;
    }

    // 从源码文本里读 `CA_BIND`（与之后的 class/struct 名字）。与 CA_REFLECT 同一条通道：按文本认。
}

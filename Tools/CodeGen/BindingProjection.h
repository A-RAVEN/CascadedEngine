#pragma once

namespace bindemit
{
    enum class BindingKind { Direct, Reverse, Skipped, Template, Rejected };

    struct BindingSlot
    {
        std::string name, native, managed;
        bool retired = false;
    };

    struct BindingCall
    {
        BindingKind kind = BindingKind::Direct;
        std::string reason;
        std::vector<Projected> params;
        std::vector<BindingSlot> slots;
        std::string returnType;
        bool needsTwoStep = false;
        bool isHandleReturn = false;
        bool isCallback = false;
        std::string twoStepRecordShort;
        std::string twoStepScalarElement;
    };

    bool projectMethod(MethodSignature const& method, BindingCall& call)
    {
        call.returnType = "void";

        // 回调参数（本 change 任务 2.1）：只允许"唯一形参就是回调"。先整体检查，再逐参投影 ——
        // 不带这个检查的话，回调跟其它形参混在一起会生成一条原生实现根本调不通的签名。
        {
            MethodCallbackInfo callbackInfo;
            std::string callbackWhyNot;
            if (analyzeCallbackMethod(method, &callbackInfo, &callbackWhyNot))
            {
                call.isCallback = true;
                call.params.push_back(
                    { callbackFunctionPointerType(callbackInfo.shape), callbackInfo.paramName + "Fn", true,
                      callbackInfo.shape });
                call.params.push_back({ "void*", callbackInfo.paramName + "User", false, {} });
                // 安装入口返回内部注册号；公开 C# setter 仍然返回 void（design D1）。
                call.returnType = "uint64_t";
                return true;
            }
            for (auto const& param : method.params)
            {
                const std::string bare = bareType(param.first);
                if (hasPrefix(bare, "castl::function") || hasPrefix(bare, "std::function"))
                {
                    call.reason = "回调投影：" + callbackWhyNot;
                    return false;
                }
            }
        }

        for (auto const& param : method.params)
        {
            const std::string spelling = trimCopy(param.first);
            const std::string bare = bareType(spelling);
            const std::string name = param.second.empty() ? std::string("arg") : param.second;
            // 注入参数（任务 3.3）：不进 C ABI、不进托管表面；thunk 从固定名钩子取值。
            if (method.injectedParams.count(param.second) > 0)
            {
                continue;
            }

            // 内存窗（任务 1.1 / design D2）：指针参数出两段 ABI（`uint8_t const*` + 长度），
            // 配对的长度参数被吸收、不再单独出参。配对表由 run() 的配对检查填；这里只消费。
            // 两张表的键：`windowLengthByPointer` 的键是**指针**下标、值是长度下标；
            // `windowPointerByLength` 的键是**长度**下标、值是指针下标。
            {
                const std::size_t paramIndex = static_cast<std::size_t>(&param - method.params.data());
                if (method.windowLengthByPointer.count(paramIndex) > 0)
                {
                    call.params.push_back({"uint8_t const*", name});
                    call.params.push_back({"uint64_t", name + "Count"});
                    continue;
                }
                if (method.windowPointerByLength.count(paramIndex) > 0)
                {
                    continue;
                }
            }

            // 字节入参（任务 2.5）：必须在通用容器判定之前，否则会拼出不存在的 `uint8_tC`。
            if (isByteVectorSpelling(spelling))
            {
                call.params.push_back({"uint8_t const*", name});
                call.params.push_back({"uint64_t", name + "Count"});
                continue;
            }
            // 独立包装值入参（任务 2.4）。
            if (isNameHashSpelling(spelling) || isPathHashSpelling(spelling))
            {
                call.params.push_back({"char const*", name});
                call.params.push_back({"uint64_t", name + "Len"});
                continue;
            }
            {
                std::string hashInner;
                if (parseHashObjWrapper(spelling, &hashInner))
                {
                    call.params.push_back({shortTypeName(hashInner) + "C const*", name});
                    continue;
                }
            }
            {
                std::string flagsInner;
                const std::size_t paramIndex = static_cast<std::size_t>(&param - method.params.data());
                const std::string canonicalSpelling =
                    paramIndex < method.paramCanonicalSpellings.size() ? method.paramCanonicalSpellings[paramIndex]
                                                                      : spelling;
                if (parseFlagsWrapper(spelling, &flagsInner) || parseFlagsWrapper(canonicalSpelling, &flagsInner))
                {
                    EnumInfo const* info = findEnumByShort(flagsInner);
                    if (info == nullptr || !isEnumUnderlyingSpelling(info->underlying))
                    {
                        call.reason = "方法级 EnumFlags 的参数 " + name + " 找不到枚举 " + flagsInner +
                                        " 的真实底层类型";
                        return false;
                    }
                    if (spelling.find('&') != std::string::npos && spelling.find("const") == std::string::npos)
                    {
                        call.reason = "EnumFlags 出参不在本 change 的支持范围内（参数 " + name + "）";
                        return false;
                    }
                    call.params.push_back({info->underlying, name});
                    continue;
                }
            }
            // 资源引用值类（任务 3.1）：四段线形 = kind 枚举 + 对象句柄 + 名称 ptr/len，
            // 全部由既有四类线形组合，不新增 C ABI 线形类别。
            {
                auto valueType = g_valueTypes.find(bare);
                if (valueType != g_valueTypes.end())
                {
                    if (spelling.find('*') != std::string::npos)
                    {
                        call.reason = "资源引用值类 " + bare +
                                        " 只支持按值 / const& 参数（指针位置不在本批支持范围内）";
                        return false;
                    }
                    call.params.push_back({"uint32_t", name + "Kind"});
                    call.params.push_back({"uint64_t", name + "Handle"});
                    call.params.push_back({"uint8_t const*", name + "Name"});
                    call.params.push_back({"uint64_t", name + "NameLen"});
                    continue;
                }
            }
            // 序列化块记录（任务 3.2）：输入方向（const& / 值），过界是 uint8_t const* + count。
            // 非 const 引用是出参方向 —— 本批只定义输入方向，生成期拒绝并留名。
            {
                auto serialized = g_serializedTypes.find(bare);
                if (serialized != g_serializedTypes.end())
                {
                    if (spelling.find('*') != std::string::npos)
                    {
                        call.reason = "序列化块记录 " + bare + " 只支持 const& / 按值入参（指针位置不支持）";
                        return false;
                    }
                    if (spelling.find('&') != std::string::npos && spelling.find("const") == std::string::npos)
                    {
                        call.reason = "序列化块记录的出参方向（非 const 引用 T&）不在本批支持范围内 —— "
                                        "本批只定义输入方向；出参投影是独立形状，留给出参投影批";
                        return false;
                    }
                    call.params.push_back({"uint8_t const*", name + "Bytes"});
                    call.params.push_back({"uint64_t", name + "Len"});
                    continue;
                }
            }
            if (hasPrefix(bare, "castl::weak_ptr") || hasPrefix(bare, "std::weak_ptr"))
            {
                call.reason = "② 所有权不明裸指针：weak_ptr 入参不投影（参数 " + name + "）";
                return false;
            }
            if (hasPrefix(bare, "castl::shared_ptr") || hasPrefix(bare, "std::shared_ptr") ||
                hasPrefix(bare, "std::unique_ptr"))
            {
                call.params.push_back({"uint64_t", name + "Handle"});
                continue;
            }
            if (hasPrefix(bare, "castl::string_view") || hasPrefix(bare, "std::string_view") ||
                bare == "castl::string" || bare == "std::string")
            {
                call.params.push_back({"char const*", name});
                call.params.push_back({"uint64_t", name + "Len"});
                continue;
            }
            if (hasPrefix(bare, "castl::vector") || hasPrefix(bare, "std::vector"))
            {
                const std::size_t open = bare.find('<');
                const std::size_t close = bare.rfind('>');
                const std::string element = (open != std::string::npos && close != std::string::npos && close > open)
                                                ? bareType(bare.substr(open + 1, close - open - 1))
                                                : std::string();
                const bool isOut = spelling.find('&') != std::string::npos &&
                                   spelling.find("const") == std::string::npos;
                if (isScalarType(element) || element == "BindScalarThing" || element == "MonitorInfo")
                {
                    if (isOut)
                    {
                        call.params.push_back({element + "C*", name + "Dst"});
                        call.params.push_back({"uint64_t", name + "Cap"});
                    }
                    else
                    {
                        call.params.push_back({element + "C const*", name});
                        call.params.push_back({"uint64_t", name + "Count"});
                    }
                }
                else
                {
                    call.params.push_back({"uint8_t const*", name + "Bytes"});
                    call.params.push_back({"uint64_t", name + "Len"});
                }
                continue;
            }
            if (hasPrefix(bare, "castl::unordered_map") || hasPrefix(bare, "castl::map") ||
                hasPrefix(bare, "castl::set") || hasPrefix(bare, "std::unordered_map"))
            {
                const std::size_t open = bare.find('<');
                const std::size_t close = bare.rfind('>');
                const std::string inside = (open != std::string::npos && close != std::string::npos && close > open)
                                               ? bare.substr(open + 1, close - open - 1)
                                               : std::string();
                const std::size_t comma = inside.find(',');
                const std::string key = trimCopy(comma == std::string::npos ? inside : inside.substr(0, comma));
                const std::string value = trimCopy(comma == std::string::npos ? std::string()
                                                                             : inside.substr(comma + 1));
                // 标量键/值不带镜像后缀（`uint32_t const*`），只有记录类型才加 `C`
                const auto mirror = [](std::string const& t) { return isScalarType(t) ? t : t + "C"; };
                call.params.push_back({mirror(key) + " const*", name + "Keys"});
                if (!value.empty())
                {
                    call.params.push_back({mirror(value) + " const*", name + "Values"});
                }
                call.params.push_back({"uint64_t", name + "Count"});
                continue;
            }
            if (hasPrefix(bare, "castl::function") || hasPrefix(bare, "std::function"))
            {
                // 走到这里说明整体形状检查没认出它（例如形参名对不上）—— 仍然拒绝，不许硬发签名。
                call.reason = "回调投影：回调参数没有通过形状检查";
                return false;
            }
            // `T&`（无 const）是出参 ⇒ 指针；`T const&` 是入参 ⇒ 走各自的形状分支（别再按指针写）
            const bool isOutRef = spelling.find('&') != std::string::npos &&
                                  spelling.find("const") == std::string::npos;
            if (isScalarType(bare))
            {
                call.params.push_back({isOutRef ? bare + "*" : (bare == "bool" ? "int32_t" : bare), name});
                continue;
            }
            // 裸指针按不透明指针原样透传（`void*` 就是 `void*`，别拼成 `voidC const*`）
            if (!bare.empty() && bare.back() == '*' || bare == "void")
            {
                call.params.push_back({spelling.find('*') != std::string::npos ? bareType(spelling) + "*" : "void*", name});
                continue;
            }
            // 枚举按定宽整数投影（矩阵第 1 行）；CXTypeKind 与 params 同序，用规范类型的 kind 认
            if (paramKindFor(method, static_cast<std::size_t>(&param - method.params.data())) ==
                static_cast<int>(CXType_Enum))
            {
                call.params.push_back({isOutRef ? "int32_t*" : "int32_t", name});
                continue;
            }
            if (spelling.find('&') != std::string::npos && spelling.find("const") == std::string::npos)
            {
                call.params.push_back({bare + "C*", name + "Out"});
                continue;
            }
            call.params.push_back({bare + "C const*", name});
        }

        // 返回本类引用（任务 2.2）：C ABI 槽返回 void；托管表面返回同一表面对象（链式）。
        if (method.returnsSelfRef)
        {
            call.returnType = "void";
            return true;
        }

        // 资源引用值类的返回位置不在本批支持范围内（只支持 const& 参数过界）。
        if (g_valueTypes.count(bareType(method.returnSpelling)) > 0)
        {
            call.reason = "资源引用值类的返回位置不在本批支持范围内（只支持 const& 参数过界）";
            return false;
        }
        // 序列化块记录的返回位置**按值/引用**不在本批支持范围内（本批只定义输入方向）；
        // 返回位置指向它的**裸指针**走 D8 的记录两段式（下面单独一支）。
        if (method.returnSpelling.find('*') == std::string::npos &&
            g_serializedTypes.count(unqualifiedName(bareType(method.returnSpelling))) > 0)
        {
            call.reason = "序列化块记录的返回位置不在本批支持范围内（本批只定义输入方向）";
            return false;
        }

        // 静态工厂（任务 2.3）：本批只接"返回纯标量记录"的值记录构造通道。
        // 返回位置含容器 / 文本 / 句柄的工厂在 run() 的镜像收集之前按"返回位置容器"拒绝。
        if (method.isStatic)
        {
            const std::string staticReturn = bareType(method.returnSpelling);
            if (staticReturn.empty() || staticReturn.back() == '*' || isScalarType(staticReturn) ||
                hasPrefix(staticReturn, "castl::vector") || hasPrefix(staticReturn, "std::vector") ||
                hasPrefix(staticReturn, "castl::string") || hasPrefix(staticReturn, "std::string") ||
                hasPrefix(staticReturn, "castl::shared_ptr") || hasPrefix(staticReturn, "std::shared_ptr") ||
                isNameHashSpelling(staticReturn) || isPathHashSpelling(staticReturn))
            {
                call.reason = "静态工厂只支持返回纯标量记录（实际 " + staticReturn + "）";
                return false;
            }
            call.returnType = shortTypeName(staticReturn) + "C";
            return true;
        }

        const std::string returnBare = bareType(method.returnSpelling);
        // 包装值返回方向不在本 change 内（spec「独立包装值与字节入参必须有确定的值语义」）。
        {
            std::string wrapperInner;
            if (isNameHashSpelling(method.returnSpelling) || isPathHashSpelling(method.returnSpelling) ||
                parseHashObjWrapper(method.returnSpelling, &wrapperInner))
            {
                call.reason = "包装值只支持独立入参，不支持返回方向（" + method.returnSpelling + "）";
                return false;
            }
            std::string flagsInner;
            if (parseFlagsWrapper(method.returnSpelling, &flagsInner) ||
                parseFlagsWrapper(method.returnCanonicalSpelling, &flagsInner))
            {
                call.reason = "EnumFlags 返回方向不在本 change 的支持范围内（" + method.returnSpelling + "）";
                return false;
            }
        }
        // `void*` 与 `void` 的 bareType 都是 `"void"`，但投影完全不同：
        //   · `void`  → 真的没有返回值
        //   · `void*` → 不透明令牌 `uint64_t`（`GetNativeWindowHandle` 就是这种，旧代码把返回值丢了）
        // 只认 `void*` 这一种拼写；其它 `T*` 返回在下面的兜底里会被拒（见 2.3 的要求）。
        const bool returnIsVoidPointer = returnBare == "void" &&
                                         method.returnSpelling.find('*') != std::string::npos;
        if (returnBare.empty() || (returnBare == "void" && !returnIsVoidPointer))
        {
            call.returnType = "void";
        }
        else if (returnIsVoidPointer)
        {
            call.returnType = "uint64_t";
        }
        else if (!returnBare.empty() && returnBare.back() != '*' &&
                 method.returnSpelling.find('*') != std::string::npos &&
                 g_bindableInterfaceNames.count(unqualifiedName(returnBare)) > 0)
        {
            // 返回**另一个可绑定接口**的裸指针（`IWindow::GetWindowSystem()` 就是这种，任务 5.3 /
            // design D9）：所有权在模块，本质是借用 —— 投成借用句柄（kind 4），释放只清槽、不销毁。
            // 其它 `T*` 仍按 ② 拒绝：没有"这是借用"的说明就不许静默绑成裸地址。
            call.returnType = "uint64_t";
            call.isHandleReturn = true;
        }
        else if (!returnBare.empty() && returnBare.back() != '*' &&
                 method.returnSpelling.find('*') != std::string::npos &&
                 g_recordReturnTypes.count(unqualifiedName(returnBare)) > 0)
        {
            // 记录两段式（本批 D8）：返回位置指向**可序列化记录**的非拥有裸指针。
            // C ABI 不发直出槽，发 `Len` / `Copy` 两个伴生（与字符串两段式同线形）：
            // 原生返回空指针 ⇒ Len 返回 0 ⇒ 托管得到 null（不解引用）。
            call.returnType = "void";
            call.needsTwoStep = true;
            call.twoStepRecordShort = unqualifiedName(returnBare);
            return true;
        }
        else if (!returnBare.empty() && returnBare.back() != '*' &&
                 method.returnSpelling.find('*') != std::string::npos)
        {
            // 所有权不明的裸指针返回（`T*`）：没有登记成可绑定接口时不能静默绑成裸地址；
            // 抽象接口尤其不能生成引用不存在公开类型的产物（任务 2.4 / 3.1）。
            call.reason = "返回的裸指针类型 " + returnBare +
                            " 不是构建期已知接口清单里的已绑定接口（未登记抽象接口不得生成悬空公开类型）";
            return false;
        }
        else if (hasPrefix(returnBare, "castl::weak_ptr") || hasPrefix(returnBare, "std::weak_ptr"))
        {
            // 弱句柄（任务 1.4 / design D1）：句柄表里存**弱引用**，不抬高 `use_count()`，
            // 对象析构后 `lock()` 失败 ⇒ 旧句柄按 1001 判失效。旧实现把 `weak_ptr` 塞进 ② 类
            // 整体拒绝，但 ② 的定义是"所有权不明的**裸指针**"，`weak_ptr` 不是裸指针。
            call.returnType = "uint64_t";
        }
        else if (hasPrefix(returnBare, "castl::shared_ptr") || hasPrefix(returnBare, "std::shared_ptr") ||
                 hasPrefix(returnBare, "std::unique_ptr"))
        {
            call.returnType = "uint64_t";
            call.isHandleReturn = true;
        }
        else if (hasPrefix(returnBare, "castl::string_view") || hasPrefix(returnBare, "std::string_view") ||
                 returnBare == "castl::string" || returnBare == "std::string" ||
                 hasPrefix(returnBare, "castl::vector") || hasPrefix(returnBare, "std::vector"))
        {
            call.returnType = "void"; // 两段式：由伴生函数拷出
            call.needsTwoStep = true;
            // 返回位置的**标量容器**（本批 1.6 / design D13）：`Count` 查条数 + `Copy` 按定长缓冲
            // 逐字节拷；元素限可 blittable 标量/枚举，其它元素（记录 / 句柄 / 文本）维持不可绑，
            // 在这里生成期点名（不静默降级）。
            if (hasPrefix(returnBare, "castl::vector") || hasPrefix(returnBare, "std::vector"))
            {
                const std::size_t open = returnBare.find('<');
                const std::size_t close = returnBare.rfind('>');
                const std::string element =
                    (open != std::string::npos && close != std::string::npos && close > open)
                        ? bareType(trimCopy(returnBare.substr(open + 1, close - open - 1)))
                        : std::string();
                std::string width = normalizeScalarSpelling(element);
                if (width.empty())
                {
                    EnumInfo const* info = findEnumBySpelling(element);
                    if (info != nullptr && isEnumUnderlyingSpelling(info->underlying))
                    {
                        width = info->underlying;
                    }
                }
                if (width.empty())
                {
                    call.reason = "返回位置的容器元素 " + element +
                                    " 不是可 blittable 标量/枚举 —— design D13 只开标量容器的两段式；"
                                    "记录容器、含句柄/文本的容器维持不可绑";
                    return false;
                }
                call.twoStepScalarElement = width;
            }
        }
        else if (method.returnKind == static_cast<int>(CXType_Enum))
        {
            call.returnType = "int32_t";
        }
        else if (isScalarType(returnBare))
        {
            call.returnType = returnBare == "bool" ? "int32_t" : returnBare;
        }
        else
        {
            call.returnType = returnBare + "C";
        }
        return true;
    }
}

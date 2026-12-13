#pragma once

// Included after the binding type registry and projectMethod. No CXCursor escapes
// into an emitter. All strings here are owned and valid after the TU is disposed.
namespace bindemit
{
    // Signatures live in the finalized InterfaceShape vectors. Build this index
    // after template expansion and never reorder those vectors after indexing.
    using CallIndex = std::map<const MethodSignature*, BindingCall>;

    inline void planCalls(CallIndex& plans, const InterfaceShape& shape, const BoundMarker& marker)
    {
        for (const auto& method : shape.methods)
        {
            auto& call = plans[&method];
            auto exclusion = marker.skipReasons.find(method.name);
            if (exclusion != marker.skipReasons.end())
            {
                call.kind = BindingKind::Skipped;
                call.reason = exclusion->second;
            }
            else if (method.isTemplate)
            {
                call.kind = BindingKind::Template;
                call.reason = "explicit instantiations only";
            }
            else if (marker.reverse && (method.isStatic || !method.isVirtual))
            {
                call.kind = BindingKind::Skipped;
                call.reason = "non-virtual reverse method";
            }
            else if (marker.reverse)
            {
                call.kind = BindingKind::Reverse;
                call.reason = "managed implementation";
            }
            else if (!projectMethod(method, call))
                call.kind = BindingKind::Rejected;
            else if (method.returnsSelfRef) call.reason = "checked self";
            else if (!method.injectedParams.empty()) call.reason = "host injection";
            else if (call.needsTwoStep) call.reason = "sized copy";
            else if (call.isCallback) call.reason = "callback";
            else call.reason = "direct";
        }
    }

    inline std::string jsonString(std::string const& text)
    {
        std::string result = "\"";
        for (unsigned char c : text)
        {
            if (c == '"' || c == '\\') result += '\\';
            if (c < 32)
            {
                char escaped[7]{};
                std::snprintf(escaped, sizeof escaped, "\\u%04x", unsigned(c));
                result += escaped;
            }
            else result += char(c);
        }
        return result + '"';
    }

    inline std::string methodKey(InterfaceShape const& shape, MethodSignature const& m)
    {
        std::string key = shape.qualifiedName + "::" + m.name;
        if (!m.specialization.empty()) key += "<" + m.specialization + ">";
        key += "(";
        for (size_t i = 0; i < m.params.size(); ++i)
        {
            if (i) key += ",";
            key += i < m.paramCanonicalSpellings.size() ? m.paramCanonicalSpellings[i] : m.params[i].first;
        }
        return key + ")" + (m.isConst ? " const" : "") + (m.isStatic ? " static" : "") +
               m.refQualifier + " -> " + m.returnCanonicalSpelling;
    }

    inline bool writeModel(std::string const& dir, const InterfaceShape& shape, const CallIndex& plans,
                           bool reverse)
    {
        const auto path = dir + "/" + qualifiedLinearName(shape.qualifiedName) + ".binding-model.json";
        std::ofstream file(path, std::ios::binary);
        file << "{\n  \"interface\":" << jsonString(shape.qualifiedName)
             << ",\"direction\":\"" << (reverse ? "reverse" : "forward") << "\",\"methods\":[";
        const char* kinds[] = {"direct", "reverse", "excluded", "template", "rejected"};
        bool first = true;
        for (const auto& m : shape.methods)
        {
            const auto& call = plans.at(&m);
            if (!first) file << ",";
            first = false;
            file << "\n    {\"signature\":" << jsonString(methodKey(shape, m))
                 << ",\"location\":" << jsonString(m.location)
                 << ",\"kind\":\"" << kinds[static_cast<int>(call.kind)] << "\""
                 << ",\"reason\":" << jsonString(call.reason)
                 << ",\"slot\":" << jsonString(call.kind == BindingKind::Direct ? m.abiName : "")
                 << ",\"self\":" << (m.returnsSelfRef ? "true" : "false")
                 << ",\"parameters\":[";
            for (size_t i = 0; i < m.params.size(); ++i)
            {
                const auto& name = m.params[i].second;
                if (i) file << ",";
                const char* policy = m.injectedParams.count(name) ? "injected" :
                    m.windowLengthByPointer.count(i) ? (m.requiredCopyParam.empty() ? "call" : "copy") :
                    m.windowPointerByLength.count(i) ? "length" :
                    (!m.requiredCopyParam.empty() && name == m.requiredCopyParam) ? "require-true" : "value";
                file << "{\"name\":" << jsonString(name) << ",\"type\":" << jsonString(m.params[i].first)
                     << ",\"passing\":\"" << policy << "\",\"default\":"
                     << jsonString(i < m.defaults.size() ? m.defaults[i] : "") << "}";
            }
            file << "],\"abiReturn\":" << jsonString(call.returnType) << ",\"abiParams\":[";
            for (size_t i = 0; i < call.params.size(); ++i)
                file << (i ? "," : "") << jsonString(call.params[i].type);
            file << "],\"slots\":[";
            for (size_t i = 0; i < call.slots.size(); ++i)
            {
                const auto& slot = call.slots[i];
                file << (i ? "," : "") << "{\"name\":" << jsonString(slot.name)
                     << ",\"native\":" << jsonString(slot.native)
                     << ",\"managed\":" << jsonString(slot.managed) << "}";
            }
            file << "]}";
        }
        file << "\n  ]\n}\n";
        file.close();
        if (!file) std::fprintf(stderr, "CodeGen: cannot publish %s\n", path.c_str());
        return bool(file);
    }

    // Record candidates never enter the ordinary ABI projection. A separate
    // emitter consumes these declarations, including the reason for exclusions.
    inline bool collectRecordDeclarations(CXTranslationUnit unit, const char* directory,
                                          const std::vector<std::string>& selected)
    {
        ClassCollector collector;
        std::vector<InterfaceShape> records;
        collector.selectedRecords = true;
        collector.wanted = &selected;
        collector.sink = &records;
        clang_visitChildren(clang_getTranslationUnitCursor(unit), collectClasses, &collector);
        for (const auto& name : selected)
        {
            auto found = std::find_if(records.begin(), records.end(), [&](const auto& r) {
                return r.qualifiedName == name;
            });
            if (found == records.end())
            {
                std::fprintf(stderr, "CodeGen: missing recording type %s\n", name.c_str());
                return false;
            }
            const auto& shape = *found;
            const auto path = std::string(directory) + "/" + qualifiedLinearName(name) + ".record.json";
            std::ofstream out(path, std::ios::binary);
            out << "{\"type\":" << jsonString(name) << ",\"methods\":[";
            bool first = true;
            for (const auto& m : shape.methods)
            {
                if (!first) out << ",";
                first = false;
                const auto& ret = m.returnCanonicalSpelling;
                const char* kind = m.isTemplate ? "template" :
                    (m.isStatic && ret == name) ? "factory" :
                    (!m.isStatic && ret == name + " &" && m.returnsSelfRef) ? "self" :
                    (!m.isStatic && ret == name + " &") ? "unverified" : "query";
                out << "\n{\"name\":" << jsonString(m.name) << ",\"kind\":" << jsonString(kind)
                    << ",\"signature\":" << jsonString(methodKey(shape, m))
                    << ",\"location\":" << jsonString(m.location) << ",\"args\":[";
                for (size_t i = 0; i < m.params.size(); ++i)
                {
                    if (i) out << ",";
                    out << "{\"type\":" << jsonString(m.params[i].first)
                        << ",\"canonical\":" << jsonString(m.paramCanonicalSpellings.at(i))
                        << ",\"name\":" << jsonString(m.params[i].second)
                        << ",\"default\":" << jsonString(m.defaults.at(i)) << "}";
                }
                out << "]}";
            }
            out << "]}\n";
            out.close();
            if (!out) return false;
        }
        return true;
    }
}

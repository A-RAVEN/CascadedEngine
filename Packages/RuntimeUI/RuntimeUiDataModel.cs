using System;
using System.Collections.Generic;

namespace Cascaded.RuntimeUI;

/// <summary>
/// 强类型 MVVM 数据模型（基于无重入轮询事件队列）：
/// 在加载 .rml 文档前声明变量与动作，Seal 后可在运行期高效读写变量并接收双向控件变更。
/// </summary>
public sealed class RuntimeUiDataModel
{
    private readonly RuntimeUiContext owner;
    private readonly Dictionary<string, Action<string>> actions = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Action<float>> floatChanged = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Action<int>> intChanged = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Action<bool>> boolChanged = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Action<string>> stringChanged = new(StringComparer.Ordinal);
    private bool sealedModel;

    public string Name { get; }
    public bool IsSealed => sealedModel;

    internal RuntimeUiDataModel(RuntimeUiContext owner, string name)
    {
        this.owner = owner;
        Name = name;
    }

    public RuntimeUiDataModel BindFloat(string varName, float initialValue = 0f, Action<float> onChanged = null)
    {
        EnsureMutable();
        owner.BindModelFloat(Name, varName, initialValue);
        if (onChanged != null) floatChanged[varName] = onChanged;
        return this;
    }

    public RuntimeUiDataModel BindInt(string varName, int initialValue = 0, Action<int> onChanged = null)
    {
        EnsureMutable();
        owner.BindModelInt(Name, varName, initialValue);
        if (onChanged != null) intChanged[varName] = onChanged;
        return this;
    }

    public RuntimeUiDataModel BindBool(string varName, bool initialValue = false, Action<bool> onChanged = null)
    {
        EnsureMutable();
        owner.BindModelBool(Name, varName, initialValue);
        if (onChanged != null) boolChanged[varName] = onChanged;
        return this;
    }

    public RuntimeUiDataModel BindString(string varName, string initialValue = "", Action<string> onChanged = null)
    {
        EnsureMutable();
        owner.BindModelString(Name, varName, initialValue ?? string.Empty);
        if (onChanged != null) stringChanged[varName] = onChanged;
        return this;
    }

    public RuntimeUiDataModel BindAction(string eventName, Action<string> handler)
    {
        EnsureMutable();
        ArgumentNullException.ThrowIfNull(handler);
        owner.BindModelEvent(Name, eventName);
        actions[eventName] = handler;
        return this;
    }

    public RuntimeUiDataModel Seal()
    {
        if (!sealedModel)
        {
            owner.SealModel(Name);
            sealedModel = true;
        }
        return this;
    }

    public void SetFloat(string varName, float value) => owner.SetModelFloat(Name, varName, value);
    public void SetInt(string varName, int value) => owner.SetModelInt(Name, varName, value);
    public void SetBool(string varName, bool value) => owner.SetModelBool(Name, varName, value);
    public void SetString(string varName, string value) => owner.SetModelString(Name, varName, value ?? string.Empty);

    public float GetFloat(string varName) => owner.GetModelFloat(Name, varName);
    public int GetInt(string varName) => owner.GetModelInt(Name, varName);
    public bool GetBool(string varName) => owner.GetModelBool(Name, varName);
    public string GetString(string varName) => owner.GetModelString(Name, varName);

    internal void DispatchAction(string eventName, string argument)
    {
        if (actions.TryGetValue(eventName, out var handler))
            handler(argument);
    }

    internal void DispatchVarChanged(RuntimeUiVarType varType, string varName, float fVal, int iVal, bool bVal, string sVal)
    {
        switch (varType)
        {
            case RuntimeUiVarType.Float:
                if (floatChanged.TryGetValue(varName, out var fh)) fh(fVal);
                break;
            case RuntimeUiVarType.Int:
                if (intChanged.TryGetValue(varName, out var ih)) ih(iVal);
                break;
            case RuntimeUiVarType.Bool:
                if (boolChanged.TryGetValue(varName, out var bh)) bh(bVal);
                break;
            case RuntimeUiVarType.String:
                if (stringChanged.TryGetValue(varName, out var sh)) sh(sVal);
                break;
        }
    }

    private void EnsureMutable()
    {
        if (sealedModel)
            throw new InvalidOperationException($"UI 数据模型 '{Name}' 已封印，不能在 Seal() 后继续绑定变量或事件。");
    }
}

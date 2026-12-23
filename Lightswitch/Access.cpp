// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Lightswitch contributors
#include "Access.hpp"

#include "Lang.hpp"

#include <oleauto.h>
#include <uiautomationclient.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include <atomic>
#include <cmath>
#include <deque>
#include <functional>
#include <utility>

namespace reader {

/// What a client asked for, on its way to the window
struct Command
{
    enum class What
    {
        Press,
        Set,
        Focus,
    } what;
    std::wstring id;
    int number = 0;
};

/// What the window and the items handed out have in common; the items may outlive the window
struct Shared
{
    HWND hwnd = nullptr;
    Host* host = nullptr; ///< null once the window is gone
    std::wstring name;
    UINT message = 0;     ///< the window's: something is in `commands`
    bool asked = false; ///< a client has asked for the window's root
    /// What clients asked for and the window hasn't done yet. Kept here, not sent along with the
    /// message: any program can post one, and a pointer in it couldn't be trusted.
    std::deque<Command> commands;
};

namespace {

/// uiautomationcore.dll's few functions, loaded from Windows' own folder the first time
struct Core
{
    decltype(&::UiaReturnRawElementProvider) Return = nullptr;
    decltype(&::UiaHostProviderFromHwnd) HostProvider = nullptr;
    decltype(&::UiaRaiseAutomationEvent) RaiseEvent = nullptr;
    decltype(&::UiaRaiseAutomationPropertyChangedEvent) RaiseProperty = nullptr;
    decltype(&::UiaRaiseStructureChangedEvent) RaiseStructure = nullptr;
    decltype(&::UiaClientsAreListening) Listening = nullptr;
    bool ok = false;

    static const Core& Get()
    {
        static const Core core = [] {
            Core c;
            HMODULE dll = LoadLibraryExW(L"uiautomationcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!dll)
                return c;
            auto load = [dll](auto& f, const char* name) {
                f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
                return f != nullptr;
            };
            c.ok = load(c.Return, "UiaReturnRawElementProvider") & load(c.HostProvider, "UiaHostProviderFromHwnd")
                & load(c.RaiseEvent, "UiaRaiseAutomationEvent") & load(c.RaiseProperty, "UiaRaiseAutomationPropertyChangedEvent")
                & load(c.RaiseStructure, "UiaRaiseStructureChangedEvent") & load(c.Listening, "UiaClientsAreListening");
            return c;
        }();
        return core;
    }
};

HRESULT Text(const std::wstring& s, BSTR* out)
{
    *out = SysAllocStringLen(s.data(), UINT(s.size()));
    return *out ? S_OK : E_OUTOFMEMORY;
}

/**
 * The window (an empty id) or one item in it. It holds the item's id only and looks the item up at
 * each call, so what it says is always what the window shows now; an item that is gone says so.
 * COM brings every call to the window's thread (ProviderOptions_UseComThreading).
 */
class Provider final : public IRawElementProviderSimple,
                       public IRawElementProviderFragment,
                       public IRawElementProviderFragmentRoot,
                       public IInvokeProvider,
                       public IToggleProvider,
                       public IRangeValueProvider,
                       public IValueProvider,
                       public ISelectionItemProvider,
                       public IExpandCollapseProvider
{
public:
    Provider(std::shared_ptr<Shared> s, std::wstring item) : shared(std::move(s)), id(std::move(item)) {}
    virtual ~Provider() = default;

    // IUnknown
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        ULONG left = --refs;
        if (left == 0)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple))
            *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == __uuidof(IRawElementProviderFragment))
            *out = static_cast<IRawElementProviderFragment*>(this);
        else if (iid == __uuidof(IRawElementProviderFragmentRoot) && Root())
            *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (Root())
            return E_NOINTERFACE;
        else if (iid == __uuidof(IInvokeProvider))
            *out = static_cast<IInvokeProvider*>(this);
        else if (iid == __uuidof(IToggleProvider))
            *out = static_cast<IToggleProvider*>(this);
        else if (iid == __uuidof(IRangeValueProvider))
            *out = static_cast<IRangeValueProvider*>(this);
        else if (iid == __uuidof(IValueProvider))
            *out = static_cast<IValueProvider*>(this);
        else if (iid == __uuidof(ISelectionItemProvider))
            *out = static_cast<ISelectionItemProvider*>(this);
        else if (iid == __uuidof(IExpandCollapseProvider))
            *out = static_cast<IExpandCollapseProvider*>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) override
    {
        *out = ProviderOptions(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown** out) override
    {
        *out = nullptr;
        if (Root())
            return S_OK;
        Item item;
        if (!Load(item))
            return UIA_E_ELEMENTNOTAVAILABLE;
        bool has = false;
        IUnknown* face = nullptr;
        auto give = [&](PATTERNID which, bool when, auto* as) {
            if (pattern == which && when) {
                has = true;
                face = as;
            }
        };
        give(UIA_InvokePatternId, item.role == Role::Button, static_cast<IInvokeProvider*>(this));
        give(UIA_TogglePatternId, item.role == Role::Switch, static_cast<IToggleProvider*>(this));
        give(UIA_RangeValuePatternId, item.role == Role::Slider, static_cast<IRangeValueProvider*>(this));
        give(UIA_ValuePatternId, !item.value.empty(), static_cast<IValueProvider*>(this));
        give(UIA_SelectionItemPatternId, item.role == Role::Choice || item.role == Role::Tab, static_cast<ISelectionItemProvider*>(this));
        give(UIA_ExpandCollapsePatternId, item.role == Role::Fold, static_cast<IExpandCollapseProvider*>(this));
        if (has) {
            face->AddRef();
            *out = face;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* out) override
    {
        VariantInit(out);
        if (!shared->host)
            return UIA_E_ELEMENTNOTAVAILABLE;
        auto text = [out](const std::wstring& s) {
            out->vt = VT_BSTR;
            return Text(s, &out->bstrVal);
        };
        auto flag = [out](bool on) {
            out->vt = VT_BOOL;
            out->boolVal = on ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        };
        auto number = [out](long n) {
            out->vt = VT_I4;
            out->lVal = n;
            return S_OK;
        };
        if (Root()) {
            switch (property) {
            case UIA_NamePropertyId: return text(shared->name);
            case UIA_ControlTypePropertyId: return number(UIA_PaneControlTypeId);
            default: return S_OK; // (the window's own provider knows the rest)
            }
        }
        Item item;
        if (!Load(item))
            return UIA_E_ELEMENTNOTAVAILABLE;
        switch (property) {
        case UIA_NamePropertyId: return text(item.name);
        case UIA_AutomationIdPropertyId: return text(item.id);
        case UIA_ControlTypePropertyId:
            switch (item.role) {
            case Role::Choice: return number(UIA_RadioButtonControlTypeId);
            case Role::Tab: return number(UIA_TabItemControlTypeId);
            case Role::Slider: return number(UIA_SliderControlTypeId);
            case Role::Text: return number(UIA_TextControlTypeId);
            default: return number(UIA_ButtonControlTypeId); // (a switch is one with a state, as in Windows' own settings)
            }
        case UIA_LocalizedControlTypePropertyId: return item.role == Role::Switch ? text(T(L"toggle switch")) : S_OK; // lang: for a screen reader: the kind of control, as Windows calls it
        case UIA_IsEnabledPropertyId: return flag(item.enabled);
        case UIA_IsKeyboardFocusablePropertyId: return flag(item.stop >= 0);
        case UIA_HasKeyboardFocusPropertyId: return flag(item.stop >= 0 && shared->host->AccessFocus() == id);
        case UIA_IsOffscreenPropertyId: return flag(!item.in_view || !IsWindowVisible(shared->hwnd));
        case UIA_IsContentElementPropertyId:
        case UIA_IsControlElementPropertyId: return flag(true);
        default: return S_OK;
        }
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override
    {
        *out = nullptr;
        return Root() && shared->host ? Core::Get().HostProvider(shared->hwnd, out) : S_OK;
    }

    // IRawElementProviderFragment
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override
    {
        *out = nullptr;
        if (!shared->host)
            return UIA_E_ELEMENTNOTAVAILABLE;
        const auto items = shared->host->AccessItems();
        if (Root()) {
            if (!items.empty() && direction == NavigateDirection_FirstChild)
                *out = new Provider(shared, items.front().id);
            else if (!items.empty() && direction == NavigateDirection_LastChild)
                *out = new Provider(shared, items.back().id);
            return S_OK;
        }
        if (direction == NavigateDirection_Parent) {
            *out = new Provider(shared, {});
            return S_OK;
        }
        const Item* self = Find(items, id);
        if (!self)
            return UIA_E_ELEMENTNOTAVAILABLE;
        size_t at = size_t(self - items.data());
        if (direction == NavigateDirection_NextSibling && at + 1 < items.size())
            *out = new Provider(shared, items[at + 1].id);
        else if (direction == NavigateDirection_PreviousSibling && at > 0)
            *out = new Provider(shared, items[at - 1].id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override
    {
        *out = nullptr;
        if (Root())
            return S_OK; // (the window's handle, which Windows adds)
        size_t hash = std::hash<std::wstring> {}(id);
        LONG parts[] = { UiaAppendRuntimeId, LONG(uint32_t(hash)), LONG(uint32_t(uint64_t(hash) >> 32)) };
        SAFEARRAY* array = SafeArrayCreateVector(VT_I4, 0, 3);
        if (!array)
            return E_OUTOFMEMORY;
        for (LONG i = 0; i < 3; i++)
            SafeArrayPutElement(array, &i, &parts[i]);
        *out = array;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override
    {
        *out = {};
        if (Root())
            return S_OK; // (the window's)
        Item item;
        if (!Load(item))
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (!item.in_view)
            return S_OK;
        double scale = shared->host->AccessScale();
        POINT origin {};
        ClientToScreen(shared->hwnd, &origin);
        *out = { origin.x + item.rect.left * scale, origin.y + item.rect.top * scale, (item.rect.right - item.rect.left) * scale,
                 (item.rect.bottom - item.rect.top) * scale };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override
    {
        *out = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return Root() ? S_OK : Post(Command::What::Focus); }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override
    {
        *out = new Provider(shared, {});
        return S_OK;
    }

    // IRawElementProviderFragmentRoot
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override
    {
        *out = nullptr;
        if (!shared->host)
            return UIA_E_ELEMENTNOTAVAILABLE;
        POINT p { LONG(std::floor(x)), LONG(std::floor(y)) };
        ScreenToClient(shared->hwnd, &p);
        float scale = shared->host->AccessScale();
        float px = float(p.x) / scale, py = float(p.y) / scale;
        const auto items = shared->host->AccessItems();
        // (the last one there: a row's buttons lie on the row)
        for (auto it = items.rbegin(); it != items.rend() && !*out; ++it)
            if (it->in_view && px >= it->rect.left && px < it->rect.right && py >= it->rect.top && py < it->rect.bottom)
                *out = new Provider(shared, it->id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override
    {
        *out = nullptr;
        if (!shared->host)
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (std::wstring focus = shared->host->AccessFocus(); !focus.empty())
            *out = new Provider(shared, std::move(focus));
        return S_OK;
    }

    // What the patterns do: posted, so that a menu or a question it opens doesn't hold up the client
    HRESULT STDMETHODCALLTYPE Invoke() override { return Post(Command::What::Press); }
    HRESULT STDMETHODCALLTYPE Toggle() override { return Post(Command::What::Press); }
    HRESULT STDMETHODCALLTYPE Select() override { return Post(Command::What::Press); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Post(Command::What::Press); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    HRESULT STDMETHODCALLTYPE Expand() override { return Unfold(true); }
    HRESULT STDMETHODCALLTYPE Collapse() override { return Unfold(false); }
    HRESULT STDMETHODCALLTYPE SetValue(double number) override { return Post(Command::What::Set, int(std::lround(number))); }
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR text) override
    {
        // The number a slider's words begin with ("70", "70 °C")
        if (!text)
            return E_INVALIDARG;
        wchar_t* end = nullptr;
        long number = std::wcstol(text, &end, 10);
        if (end == text)
            return E_INVALIDARG;
        return SetValue(double(std::clamp(number, -100000L, 100000L)));
    }

    // ... and say
    HRESULT STDMETHODCALLTYPE get_ToggleState(::ToggleState* out) override
    {
        return With([&](const Item& i) { *out = i.on ? ToggleState_On : ToggleState_Off; });
    }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* out) override
    {
        return With([&](const Item& i) { *out = i.on; });
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) override
    {
        *out = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(::ExpandCollapseState* out) override
    {
        return With([&](const Item& i) { *out = i.on ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed; });
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* out) override
    {
        return With([&](const Item& i) { *out = i.number; });
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* out) override
    {
        *out = nullptr;
        Item item;
        return Load(item) ? Text(item.value, out) : UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) override
    {
        return With([&](const Item& i) { *out = i.role != Role::Slider || !i.enabled; });
    }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* out) override
    {
        return With([&](const Item& i) { *out = i.high; });
    }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* out) override
    {
        return With([&](const Item& i) { *out = i.low; });
    }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* out) override
    {
        *out = 10;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* out) override
    {
        *out = 1;
        return S_OK;
    }

private:
    std::atomic<ULONG> refs { 1 };
    std::shared_ptr<Shared> shared;
    std::wstring id;

    bool Root() const { return id.empty(); }
    bool Load(Item& item) const
    {
        if (!shared->host)
            return false;
        const auto items = shared->host->AccessItems();
        const Item* found = Find(items, id);
        if (found)
            item = *found;
        return found != nullptr;
    }
    template<typename F> HRESULT With(F say) const
    {
        Item item;
        if (!Load(item))
            return UIA_E_ELEMENTNOTAVAILABLE;
        say(item);
        return S_OK;
    }
    HRESULT Post(Command::What what, int number = 0) const
    {
        Item item;
        if (!Load(item))
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (!item.enabled)
            return UIA_E_ELEMENTNOTENABLED;
        if (!PostMessageW(shared->hwnd, shared->message, 0, 0))
            return E_FAIL;
        shared->commands.push_back({ what, id, number });
        return S_OK;
    }
    HRESULT Unfold(bool open) const
    {
        Item item;
        if (!Load(item))
            return UIA_E_ELEMENTNOTAVAILABLE;
        return item.on == open ? S_OK : Post(Command::What::Press);
    }
};

} // namespace

Window::Window(HWND hwnd, Host& host, std::wstring name, UINT message) : shared(std::make_shared<Shared>())
{
    shared->hwnd = hwnd;
    shared->host = &host;
    shared->name = std::move(name);
    shared->message = message;
}

Window::~Window()
{
    // (Microsoft's advice: the window's providers are let go of before it is destroyed)
    if (shared->asked)
        Core::Get().Return(shared->hwnd, 0, 0, nullptr);
    shared->host = nullptr;
}

void Window::Rename(std::wstring name)
{
    shared->name = std::move(name);
}

IRawElementProviderSimple* Window::Root() const
{
    return new Provider(shared, {});
}

bool Window::GetObject(WPARAM wParam, LPARAM lParam, LRESULT& result)
{
    if (long(lParam) != UiaRootObjectId || !Core::Get().ok)
        return false;
    shared->asked = true;
    auto* root = Root();
    result = Core::Get().Return(shared->hwnd, wParam, lParam, root);
    root->Release();
    return true;
}

void Window::Do()
{
    if (shared->commands.empty() || !shared->host)
        return;
    const Command command = shared->commands.front();
    shared->commands.pop_front();
    switch (command.what) {
    case Command::What::Press: shared->host->AccessPress(command.id); break;
    case Command::What::Set: shared->host->AccessSet(command.id, command.number); break;
    case Command::What::Focus: shared->host->AccessSetFocus(command.id); break;
    }
}

void Window::Changed()
{
    if (!shared->asked || !Core::Get().Listening())
        return;
    const auto& core = Core::Get();
    const auto items = shared->host->AccessItems();
    std::vector<std::wstring> ids;
    for (const auto& i : items)
        ids.push_back(i.id);
    if (ids != last_ids) {
        last_ids = std::move(ids);
        auto* root = new Provider(shared, {});
        int none[1] = {};
        core.RaiseStructure(root, StructureChangeType_ChildrenInvalidated, none, 0);
        root->Release();
    }
    const Item* found = Find(items, shared->host->AccessFocus());
    if (!found) {
        last = {};
        return;
    }
    const Item now = *found;
    const Item before = std::exchange(last, now);
    auto* self = new Provider(shared, now.id);
    if (before.id != now.id) {
        if (GetForegroundWindow() == shared->hwnd)
            core.RaiseEvent(self, UIA_AutomationFocusChangedEventId);
    } else {
        auto raise = [&](PROPERTYID property, long was, long is, VARTYPE type) {
            VARIANT a, b;
            VariantInit(&a);
            VariantInit(&b);
            a.vt = b.vt = type;
            if (type == VT_R8) {
                a.dblVal = was;
                b.dblVal = is;
            } else if (type == VT_BOOL) {
                a.boolVal = was ? VARIANT_TRUE : VARIANT_FALSE;
                b.boolVal = is ? VARIANT_TRUE : VARIANT_FALSE;
            } else {
                a.lVal = was;
                b.lVal = is;
            }
            core.RaiseProperty(self, property, a, b);
        };
        auto raise_text = [&](PROPERTYID property, const std::wstring& was, const std::wstring& is) {
            VARIANT a, b;
            VariantInit(&a);
            VariantInit(&b);
            a.vt = b.vt = VT_BSTR;
            Text(was, &a.bstrVal);
            Text(is, &b.bstrVal);
            core.RaiseProperty(self, property, a, b);
            VariantClear(&a);
            VariantClear(&b);
        };
        if (before.on != now.on) {
            if (now.role == Role::Switch)
                raise(UIA_ToggleToggleStatePropertyId, before.on, now.on, VT_I4);
            else if (now.role == Role::Fold)
                raise(UIA_ExpandCollapseExpandCollapseStatePropertyId, before.on, now.on, VT_I4);
            else
                raise(UIA_SelectionItemIsSelectedPropertyId, before.on, now.on, VT_BOOL);
        }
        if (before.value != now.value)
            raise_text(UIA_ValueValuePropertyId, before.value, now.value);
        if (before.number != now.number)
            raise(UIA_RangeValueValuePropertyId, before.number, now.number, VT_R8);
        if (before.name != now.name)
            raise_text(UIA_NamePropertyId, before.name, now.name);
    }
    self->Release();
}

} // namespace reader

// 跨头文件资源 / 发行接口的行为判据（csharp-render-binding-foundations 任务 1.2）。
//
// 判的是四件事：
//   ① 发行者入口与目标入口分别校验：资源句柄由 `IBindRenderOwner` 发行，`IBindRenderResource`
//      的发行者入口必须拒绝，目标入口必须解析到同一对象；
//   ② `shared_ptr<T>` 入参按目标类型反查重建：原生实现收到的是同一对象；错误目标类型不进入实现；
//   ③ 弱返回句柄不抬高 `use_count`，对象被回收后判失效（不依赖任何释放动作）；
//   ④ 借用返回的目标解析要求发行者见证存活；无见证 / 见证过期都拒绝，两类释放都能清表项并进位，
//      强句柄释放后表项里的 `strong` 为空。
//
// 测试直接 include 生成物，所以句柄表与错误通道在同一个翻译单元里可见（这是规范要求的判据口径）。
#include "ca_bind_fixture__IBindRenderOwner.Bindings.cpp"
#include "ca_bind_fixture__IBindRenderResource.Bindings.cpp"
#include "ca_bind_fixture__IBindRenderResourceAlt.Bindings.cpp"

#include <cstdio>
#include <cstring>
#include <functional>

namespace
{
	class FakeOwner;

	class FakeResource final : public ca_bind_fixture::IBindRenderResource
	{
	public:
		FakeResource(castl::weak_ptr<ca_bind_fixture::IBindRenderOwner> ownerWeak,
			ca_bind_fixture::IBindRenderOwner* ownerRaw, uint32_t id)
			: m_ownerWeak(ownerWeak), m_ownerRaw(ownerRaw), m_id(id)
		{
		}

		~FakeResource() { if (onDestroy) onDestroy(); }
		std::function<void()> onDestroy;

		uint32_t GetResourceId() const override
		{
			return m_id;
		}

		castl::string GetResourceName() const override
		{
			return castl::string("resource");
		}

		castl::weak_ptr<ca_bind_fixture::IBindRenderOwner> GetOwnerWeak() override
		{
			return m_ownerWeak;
		}

		ca_bind_fixture::IBindRenderOwner* GetOwnerBorrowed() override
		{
			return m_ownerRaw;
		}

	private:
		castl::weak_ptr<ca_bind_fixture::IBindRenderOwner> m_ownerWeak;
		ca_bind_fixture::IBindRenderOwner* m_ownerRaw = nullptr;
		uint32_t m_id = 0;
	};

	class FakeAltResource final : public ca_bind_fixture::IBindRenderResourceAlt
	{
	public:
		explicit FakeAltResource(uint32_t id) : m_id(id) {}
		uint32_t GetAltId() const override { return m_id; }
	private:
		uint32_t m_id = 0;
	};

	class FakeOwner final : public ca_bind_fixture::IBindRenderOwner
	{
	public:
		castl::shared_ptr<ca_bind_fixture::IBindRenderResource> CreateResource(uint32_t id) override
		{
			++createCalls;
			createdShared = castl::shared_ptr<ca_bind_fixture::IBindRenderResource>(
				new FakeResource(selfWeak, this, id));
			created = createdShared.get();
			return createdShared;
		}

		castl::weak_ptr<ca_bind_fixture::IBindRenderResource> PeekResource() override
		{
			return castl::weak_ptr<ca_bind_fixture::IBindRenderResource>(createdShared);
		}

		ca_bind_fixture::IBindRenderResource* BorrowResource() override
		{
			return createdShared.get();
		}

		void UseResource(castl::shared_ptr<ca_bind_fixture::IBindRenderResource> resource) override
		{
			++useCalls;
			lastUsed = resource.get();
			lastUsedId = resource ? resource->GetResourceId() : 0u;
		}

		void UseAltResource(castl::shared_ptr<ca_bind_fixture::IBindRenderResourceAlt>) override
		{
			++useAltCalls;
		}

		castl::shared_ptr<ca_bind_fixture::IBindRenderResourceAlt> CreateAltResource(uint32_t id) override
		{
			return castl::shared_ptr<ca_bind_fixture::IBindRenderResourceAlt>(new FakeAltResource(id));
		}

		uint32_t LastUsedId() const override { return lastUsedId; }

		castl::weak_ptr<ca_bind_fixture::IBindRenderOwner> selfWeak;
		castl::shared_ptr<ca_bind_fixture::IBindRenderResource> createdShared;
		ca_bind_fixture::IBindRenderResource* created = nullptr;
		ca_bind_fixture::IBindRenderResource* lastUsed = nullptr;
		ca_bind_fixture::IBindRenderResourceAlt* lastAlt = nullptr;
		uint32_t lastUsedId = 0;
		int createCalls = 0;
		int useCalls = 0;
		int useAltCalls = 0;
	};

	bool Expect(bool condition, char const* what)
	{
		if (!condition)
		{
			std::printf("  [跨接口] 失败：%s\n", what);
		}
		return condition;
	}

	uint64_t HandleIndex(uint64_t handle)
	{
		return handle & ((1ull << ca_bind_fixture__IBindRenderOwner_HANDLE_INDEX_BITS) - 1ull);
	}

	bool ReusesIndex(uint64_t previous, uint64_t issued)
	{
		return previous != 0u && issued != 0u && previous != issued && HandleIndex(previous) == HandleIndex(issued);
	}

	// 仅保留一条指向 owner 的表内凭据。owner 和资源在原生侧始终存活。
	bool CheckBorrowChain(bool dropRoot)
	{
		FakeOwner owner;
		const auto root = ca_bind_fixture__IBindRenderOwner__CreateResource(&owner, 77);
		void* resource = ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&owner, root);
		if (!Expect(root && resource && resource == owner.created, "链首资源不可解析")) return false;
		const auto middle = ca_bind_fixture__IBindRenderResource__GetOwnerBorrowed(resource);
		auto* resolved = ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(&owner, middle);
		if (!Expect(middle && resolved == &owner && !ca_bind_fixture__IBindRenderOwner__LastErrorCode(&owner),
			"借用链中间对象不可解析")) return false;
		const auto leaf = ca_bind_fixture__IBindRenderOwner__BorrowResource(resolved);
		bool ok = Expect(leaf && HandleIndex(leaf) != HandleIndex(root) &&
			HandleIndex(middle) != HandleIndex(leaf) && HandleIndex(middle) != HandleIndex(root) &&
			ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&owner, leaf) == resource &&
			!ca_bind_fixture__IBindRenderResource__LastErrorCode(&owner) &&
			ca_bind_fixture__IBindRenderOwner__ResolveHandle(&owner, leaf) == resource &&
			owner.createdShared.use_count() == 2, "完整借用链应通过两类解析且不延长资源寿命");
		const auto expired = [&] {
			return ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&owner, leaf) == nullptr &&
				ca_bind_fixture__IBindRenderResource__LastErrorCode(&owner) == 1001 &&
				ca_bind_fixture__IBindRenderOwner__ResolveHandle(&owner, leaf) == nullptr &&
				ca_bind_fixture__IBindRenderOwner__LastErrorCode(&owner) == 1001;
		};
		if (dropRoot)
		{
			ca_bind_fixture__IBindRenderOwner__ReleaseHandle(&owner, root);
			ok = Expect(!ca_bind_fixture__IBindRenderOwner__LastErrorCode(&owner) &&
				owner.createdShared.get() == resource && owner.createdShared.use_count() == 1 &&
				!ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(&owner, middle) &&
				ca_bind_fixture__IBindRenderOwner__LastErrorCode(&owner) == 1001 && expired(),
				"根见证失效后仍允许解析第二层借用") && ok;
		}
		else
		{
			ca_bind_fixture__IBindRenderResource__ReleaseHandle(resource, middle);
			ok = Expect(!ca_bind_fixture__IBindRenderResource__LastErrorCode(resource) &&
				ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&owner, root) == resource && expired(),
				"中间见证归还后仍允许解析末端借用") && ok;
		}
		const auto fresh = ca_bind_fixture__IBindRenderOwner__CreateAltResource(&owner, 78);
		ok = Expect(ReusesIndex(dropRoot ? root : middle, fresh) && expired(),
			"见证同序号复用后旧链恢复") && ok;
		if (dropRoot)
		{
			const auto later = ca_bind_fixture__IBindRenderOwner__BorrowResource(&owner);
			ok = Expect(later && !ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&owner, later) &&
				ca_bind_fixture__IBindRenderResource__LastErrorCode(&owner) == 1001,
				"失效中间槽仍成为新借用见证") && ok;
			ca_bind_fixture__IBindRenderOwner__ReleaseHandle(&owner, later);
			ca_bind_fixture__IBindRenderOwner__ReleaseTargetHandle(&owner, middle);
			ok = Expect(!ca_bind_fixture__IBindRenderOwner__LastErrorCode(&owner), "过期中间借用未能清理") && ok;
		}
		else ca_bind_fixture__IBindRenderOwner__ReleaseHandle(&owner, root);
		ca_bind_fixture__IBindRenderResource__ReleaseTargetHandle(&owner, leaf);
		ok = Expect(!ca_bind_fixture__IBindRenderResource__LastErrorCode(&owner), "过期末端借用未能清理") && ok;
		ca_bind_fixture__IBindRenderResource__ReleaseTargetHandle(&owner, leaf);
		ok = Expect(ca_bind_fixture__IBindRenderResource__LastErrorCode(&owner) == 1001, "末端借用重复清理未拒绝") && ok;
		ca_bind_fixture__IBindRenderOwner__ReleaseHandle(&owner, fresh);
		return ok;
	}

	bool CheckMissingWitness()
	{
		auto owner = std::make_shared<FakeOwner>();
		owner->selfWeak = owner;
		owner->CreateResource(91);
		FakeResource stack(owner, owner.get(), 92);
		const auto legacy = ca_bind_fixture__IBindRenderResource__GetOwnerBorrowed(&stack);
		bool ok = Expect(legacy && ca_bind_fixture__IBindRenderResource__ResolveHandle(&stack, legacy) == owner.get() &&
			!ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(&stack, legacy) &&
			ca_bind_fixture__IBindRenderOwner__LastErrorCode(&stack) == 1001, "无见证旧发行入口与目标入口未隔离");
		const auto next = ca_bind_fixture__IBindRenderOwner__BorrowResource(owner.get());
		ok = Expect(next && !ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&stack, next) &&
			ca_bind_fixture__IBindRenderResource__LastErrorCode(&stack) == 1001,
			"无见证借用不能充当第二层目标见证") && ok;
		// 同一地址还存在有效弱凭据时应继续查找，不能被无效候选遮蔽。
		const auto weak = ca_bind_fixture__IBindRenderResource__GetOwnerWeak(&stack);
		const auto valid = ca_bind_fixture__IBindRenderOwner__BorrowResource(owner.get());
		ca_bind_fixture__IBindRenderResource__ReleaseHandle(&stack, legacy);
		ok = Expect(weak && valid &&
			ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&stack, valid) == owner->created,
			"无效候选遮蔽了有效弱见证") && ok;
		ca_bind_fixture__IBindRenderOwner__ReleaseHandle(owner.get(), next);
		ca_bind_fixture__IBindRenderOwner__ReleaseHandle(owner.get(), valid);
		ca_bind_fixture__IBindRenderResource__ReleaseHandle(&stack, weak);
		return ok;
	}

	bool CheckNestedRelease(bool target)
	{
		FakeOwner owner, other;
		const auto release = target ? ca_bind_fixture__IBindRenderResource__ReleaseTargetHandle
		                            : ca_bind_fixture__IBindRenderOwner__ReleaseCreateResource;
		const auto code = target ? ca_bind_fixture__IBindRenderResource__LastErrorCode
		                         : ca_bind_fixture__IBindRenderOwner__LastErrorCode;
		const auto text = target ? ca_bind_fixture__IBindRenderResource__LastErrorText
		                         : ca_bind_fixture__IBindRenderOwner__LastErrorText;
		const auto handle = ca_bind_fixture__IBindRenderOwner__CreateResource(&owner, 99);
		if (!handle || !owner.created) return false;
		int calls = 0, inner = -1;
		static_cast<FakeResource*>(owner.created)->onDestroy = [&] {
			++calls;
			release(&owner, handle);
			inner = code(&owner);
		};
		owner.createdShared.reset();
		char before[256]{}, after[256]{}, outerText[256]{};
		release(&other, 0);
		bool ok = Expect(code(&other) == 1001 && text(&other, before, sizeof before), "未建立另一个实例的错误");
		release(&owner, handle);
		const auto outer = code(&owner);
		const auto length = text(&owner, outerText, sizeof outerText);
		ok = Expect(calls == 1 && inner == 1001 && !outer && !length && !outerText[0],
			target ? "目标释放的外层成功被内层错误覆盖" : "发行者释放的外层成功被内层错误覆盖") && ok;
		ok = Expect(code(&other) == 1001 && text(&other, after, sizeof after) && !std::strcmp(before, after),
			"重入清理影响了另一实例的错误") && ok;
		release(&owner, handle);
		ok = Expect(code(&owner) == 1001 && calls == 1, "重复归还应保留失败错误") && ok;
		const auto fresh = ca_bind_fixture__IBindRenderOwner__CreateAltResource(&owner, 100);
		ok = Expect(ReusesIndex(handle, fresh) && (fresh >> 48) == (handle >> 48) + 1 &&
			!ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(&owner, handle),
			"重入释放未恰好进位一次") && ok;
		ca_bind_fixture__IBindRenderOwner__ReleaseHandle(&owner, fresh);
		return ok;
	}
}

bool RunBindingsCrossInterfaceTest()
{
	auto ownerShared = castl::shared_ptr<FakeOwner>(new FakeOwner());
	FakeOwner* owner = ownerShared.get();
	owner->selfWeak = castl::weak_ptr<ca_bind_fixture::IBindRenderOwner>(ownerShared);
	bool ok = CheckBorrowChain(true);
	ok = CheckBorrowChain(false) && ok;
	ok = CheckMissingWitness() && ok;
	ok = CheckNestedRelease(false) && ok;
	ok = CheckNestedRelease(true) && ok;

	// ---- ① 强返回：发行者入口 / 目标入口分别校验 ----
	const uint64_t strong = ca_bind_fixture__IBindRenderOwner__CreateResource(owner, 42u);
	ok = Expect(strong != 0ull && owner->createCalls == 1, "CreateResource 没有拿到句柄") && ok;
	ok = Expect(owner->created != nullptr, "原生实现没有拿到创建出来的资源") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveHandle(owner, strong) == nullptr &&
		ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE,
		"资源接口的发行者入口没有拒绝别的接口发行的句柄") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderOwner__ResolveHandle(owner, strong) == owner->created,
		"发行者入口没有解析到发行者自己的句柄") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, strong) == owner->created,
		"资源目标入口没有按目标类型解析跨头文件句柄") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(owner, strong) == nullptr &&
		ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"目标入口没有拒绝错误的目标类型") && ok;

	// ---- ② shared_ptr 入参按目标类型反查重建 ----
	ca_bind_fixture__IBindRenderOwner__UseResource(owner, strong);
	ok = Expect(owner->useCalls == 1 && owner->lastUsed == owner->created,
		"shared_ptr 入参没有重建到同一对象") && ok;
	const int useCallsBefore = owner->useCalls;
	ca_bind_fixture__IBindRenderOwner__UseAltResource(owner, strong);
	ok = Expect(owner->useAltCalls == 0 &&
		ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"错误目标类型的 shared_ptr 入参进入了原生实现") && ok;
	ok = Expect(owner->useCalls == useCallsBefore, "错误目标类型的调用改动了原生实现状态") && ok;

	// ---- ③ 弱返回：不抬高引用计数，对象回收后判失效 ----
	const long useCountBefore = owner->createdShared.use_count();
	const uint64_t weak = ca_bind_fixture__IBindRenderOwner__PeekResource(owner);
	const long useCountAfter = owner->createdShared.use_count();
	ok = Expect(weak != 0ull && useCountBefore == useCountAfter,
		"弱返回句柄抬高了 use_count") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, weak) == owner->created,
		"弱返回句柄在对象存活时解析失败") && ok;
	// 先释放强句柄（表项里的强引用），再让实现自己回收对象：只有两步都做完，弱句柄才该判失效。
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateResource(owner, strong);
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, weak) == owner->created,
		"强句柄释放后、对象仍被持有者保活时弱句柄不该失效") && ok;
	const castl::weak_ptr<ca_bind_fixture::IBindRenderResource> witness = owner->createdShared;
	owner->createdShared.reset();
	ok = Expect(witness.expired(), "弱句柄样本的目标尚未析构") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, weak) == nullptr &&
		ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE,
		"对象回收后弱返回句柄没有判失效") && ok;
	ca_bind_fixture__IBindRenderResource__ReleaseTargetHandle(owner, weak);
	ok = Expect(ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == 0,
		"目标入口不能清理已过期的弱句柄") && ok;
	const uint64_t reusedWeak = ca_bind_fixture__IBindRenderOwner__CreateAltResource(owner, 6u);
	ok = Expect(ReusesIndex(weak, reusedWeak) &&
		ca_bind_fixture__IBindRenderResourceAlt__ResolveTargetHandle(owner, reusedWeak) != nullptr &&
		ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, weak) == nullptr,
		"目标清理过期弱句柄后，Alt 资源未复用该槽或旧句柄仍可解析") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateAltResource(owner, reusedWeak);

	// ---- ④ 借用 + 见证：见证存活时目标解析成功，见证过期后拒绝 ----
	const uint64_t borrowedIssuer = ca_bind_fixture__IBindRenderOwner__CreateResource(owner, 7u);
	void* resourceSelf = ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, borrowedIssuer);
	if (!Expect(resourceSelf != nullptr, "借用场景拿不到资源对象"))
	{
		return false;
	}
	const uint64_t ownerWeak = ca_bind_fixture__IBindRenderResource__GetOwnerWeak(resourceSelf);
	ok = Expect(ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(owner, ownerWeak) == owner,
		"弱返回的跨头文件目标解析失败") && ok;
	const uint64_t borrowedForTarget = ca_bind_fixture__IBindRenderResource__GetOwnerBorrowed(resourceSelf);
	const uint64_t borrowedForIssuer = ca_bind_fixture__IBindRenderResource__GetOwnerBorrowed(resourceSelf);
	ok = Expect(borrowedForTarget != 0u && borrowedForIssuer != 0u &&
		HandleIndex(borrowedForTarget) != HandleIndex(borrowedForIssuer) &&
		ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(owner, borrowedForTarget) == owner &&
		ca_bind_fixture__IBindRenderResource__ResolveHandle(resourceSelf, borrowedForIssuer) == owner,
		"见证存活时，目标和发行者没有各自解析独立的借用样本") && ok;
	// ownerShared 和 createdShared 继续持有两个对象。这里只撤销借用见证的句柄。
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateResource(owner, borrowedIssuer);
	ok = Expect(ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(owner, borrowedForTarget) == nullptr &&
		ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"见证过期后借用句柄目标解析没有被拒绝") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveHandle(resourceSelf, borrowedForIssuer) == nullptr &&
		ca_bind_fixture__IBindRenderResource__LastErrorCode(resourceSelf) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE,
		"见证过期后借用句柄发行者解析没有被拒绝") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseTargetHandle(owner, borrowedForTarget);
	ok = Expect(ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == 0,
		"目标入口不能清理见证过期的借用句柄") && ok;
	const uint64_t reusedTargetBorrow = ca_bind_fixture__IBindRenderOwner__CreateAltResource(owner, 8u);
	ok = Expect(ReusesIndex(borrowedForTarget, reusedTargetBorrow), "目标清理的借用槽没有被复用") && ok;
	ca_bind_fixture__IBindRenderResource__ReleaseHandle(resourceSelf, borrowedForIssuer);
	ok = Expect(ca_bind_fixture__IBindRenderResource__LastErrorCode(resourceSelf) == 0,
		"发行者入口不能清理见证过期的借用句柄") && ok;
	const uint64_t reusedIssuerBorrow = ca_bind_fixture__IBindRenderOwner__CreateAltResource(owner, 9u);
	ok = Expect(ReusesIndex(borrowedForIssuer, reusedIssuerBorrow) &&
		ca_bind_fixture__IBindRenderResourceAlt__ResolveTargetHandle(owner, reusedTargetBorrow) != nullptr &&
		ca_bind_fixture__IBindRenderResourceAlt__ResolveTargetHandle(owner, reusedIssuerBorrow) != nullptr &&
		ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(owner, borrowedForTarget) == nullptr &&
		ca_bind_fixture__IBindRenderResource__ResolveHandle(resourceSelf, borrowedForIssuer) == nullptr,
		"发行者清理的借用槽没有被复用，或复用后新旧句柄未隔离") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateAltResource(owner, reusedTargetBorrow);
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateAltResource(owner, reusedIssuerBorrow);
	ca_bind_fixture__IBindRenderOwner__ReleaseTargetHandle(owner, ownerWeak);

	// ---- ⑤ 无见证借用：栈上的资源对象不在表里 ----
	FakeResource stackResource(castl::weak_ptr<ca_bind_fixture::IBindRenderOwner>(ownerShared), owner, 3u);
	const uint64_t noWitness = ca_bind_fixture__IBindRenderResource__GetOwnerBorrowed(&stackResource);
	ok = Expect(noWitness != 0ull, "无见证借用没有拿到句柄") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderOwner__ResolveTargetHandle(owner, noWitness) == nullptr &&
		ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"无见证借用句柄通过了目标解析") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseTargetHandle(owner, noWitness);
	{
		const uint64_t index = HandleIndex(noWitness);
		ok = Expect(index >= 1ull && index <= ca_bind_fixture__IBindRenderOwner_handles.size() &&
			ca_bind_fixture__IBindRenderOwner_handles[index - 1u].kind == 0u,
			"无见证借用释放没有清掉表项") && ok;
	}

	// ---- ⑥ 错角色和重复释放不得把槽放入分配链，合法释放后才可复用一次 ----
	const uint64_t released = ca_bind_fixture__IBindRenderOwner__CreateResource(owner, 9u);
	const uint64_t releasedIndex = HandleIndex(released);
	ca_bind_fixture__IBindRenderResource__ReleaseHandle(owner, released);
	ok = Expect(ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE,
		"用目标接口调用发行者释放未报失效") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseTargetHandle(owner, released);
	ok = Expect(ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"用发行接口调用目标释放未报失效") && ok;
	const uint64_t occupied = ca_bind_fixture__IBindRenderOwner__CreateAltResource(owner, 10u);
	ok = Expect(occupied != 0u && HandleIndex(occupied) != releasedIndex &&
		ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, released) == owner->created,
		"错角色释放让仍活着的槽可分配，或破坏了原句柄") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateResource(owner, released);
	ok = Expect(ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == 0 &&
		releasedIndex >= 1ull && releasedIndex <= ca_bind_fixture__IBindRenderOwner_handles.size() &&
		ca_bind_fixture__IBindRenderOwner_handles[releasedIndex - 1u].kind == 0u &&
		ca_bind_fixture__IBindRenderOwner_handles[releasedIndex - 1u].strong == nullptr,
		"释放后表项仍持有强引用") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseHandle(owner, released);
	ok = Expect(ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"发行者重复释放未报失效") && ok;
	ca_bind_fixture__IBindRenderResource__ReleaseTargetHandle(owner, released);
	ok = Expect(ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE,
		"目标重复释放未报失效") && ok;
	const uint64_t reused = ca_bind_fixture__IBindRenderOwner__CreateResource(owner, 11u);
	const uint64_t next = ca_bind_fixture__IBindRenderOwner__CreateAltResource(owner, 12u);
	ok = Expect(ReusesIndex(released, reused) && next != 0u && HandleIndex(next) != releasedIndex &&
		ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, reused) == owner->created &&
		ca_bind_fixture__IBindRenderResourceAlt__ResolveTargetHandle(owner, next) != nullptr &&
		ca_bind_fixture__IBindRenderResourceAlt__ResolveTargetHandle(owner, occupied) != nullptr,
		"合法归还后没有恰好复用一次，或重复释放破坏了其他活动槽") && ok;
	ca_bind_fixture__IBindRenderResource__ReleaseTargetHandle(owner, released);
	ok = Expect(ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE &&
		ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, reused) == owner->created,
		"旧代际释放未被拒绝，或破坏了同目标类型的新代际") && ok;
	const int useCallsAfterRelease = owner->useCalls;
	ca_bind_fixture__IBindRenderOwner__UseResource(owner, released);
	ok = Expect(owner->useCalls == useCallsAfterRelease &&
		ca_bind_fixture__IBindRenderOwner__LastErrorCode(owner) == ca_bind_fixture__IBindRenderOwner_ERROR_STALE_HANDLE,
		"释放后的旧句柄进入了原生实现") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateAltResource(owner, occupied);
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateAltResource(owner, next);
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateResource(owner, reused);

	// ---- ⑦ Alt 资源同样按目标类型解析 ----
	const uint64_t alt = ca_bind_fixture__IBindRenderOwner__CreateAltResource(owner, 11u);
	ok = Expect(alt != 0ull, "Alt 资源没有拿到句柄") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResourceAlt__ResolveTargetHandle(owner, alt) != nullptr,
		"Alt 目标入口没有解析自己的句柄") && ok;
	ok = Expect(ca_bind_fixture__IBindRenderResource__ResolveTargetHandle(owner, alt) == nullptr &&
		ca_bind_fixture__IBindRenderResource__LastErrorCode(owner) == ca_bind_fixture__IBindRenderResource_ERROR_STALE_HANDLE,
		"资源目标入口没有拒绝 Alt 句柄") && ok;
	ca_bind_fixture__IBindRenderOwner__ReleaseCreateAltResource(owner, alt);

	return ok;
}

#pragma once

// The shared Papyrus VM dispatch helper the store uses to write PapyrusUtil
// StorageUtil values. Internal to this plugin.
//
// GAME THREAD ONLY. Args are always a fresh MakeFunctionArguments block (the VM
// takes ownership). A default-constructed (null) callback smart pointer is
// deliberately avoided; the no-op callback below is refcounted by the VM.

#include <RE/Skyrim.h>

namespace fam::vm
{
	class NoopStackCallback : public RE::BSScript::IStackCallbackFunctor
	{
	public:
		void operator()(RE::BSScript::Variable) override {}
		void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
	};

	inline bool DispatchStatic(const char* a_class, const char* a_fn,
		RE::BSScript::IFunctionArguments* a_args)
	{
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm) {
			delete a_args;
			return false;
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback{ new NoopStackCallback() };
		RE::BSFixedString className(a_class);
		RE::BSFixedString fnName(a_fn);
		return vm->DispatchStaticCall(className, fnName, a_args, callback);
	}
}

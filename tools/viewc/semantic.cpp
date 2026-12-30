#include <clang/AST/ASTConsumer.h>
#include <clang/AST/Attr.h>
#include <clang/AST/DeclCXX.h>
#include <clang/AST/ExprCXX.h>
#include <clang/Basic/Builtins.h>
#include <clang/Basic/SourceManager.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendPluginRegistry.h>
#include <llvm/ADT/SmallPtrSet.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

import retinue.ui.dialect;

namespace
{
	using namespace clang;

	using retinue::ui::dialect::Role;

	bool marked(const Decl* declaration, Role role)
	{
		for (auto* attr : declaration->specific_attrs<AnnotateAttr>())
		{
			if (attr->getAnnotation() != "retinue" || attr->args_size() != 1) continue;
			// Clang attaches a folded constant even for scoped enums, which
			// cannot be implicitly converted to an integer expression.
			auto* tag = dyn_cast<ConstantExpr>(*attr->args_begin());
			if (tag && tag->getResultAPValueKind() == APValue::Int &&
				tag->getResultAsAPSInt() == static_cast<unsigned>(role))
				return true;
		}
		return false;
	}

	bool conforms(const CXXRecordDecl* record, Role role)
	{
		auto* type = record ? record->getDefinition() : nullptr;
		if (!type || !type->isCompleteDefinition()) return false;
		if (marked(type, role)) return true;
		for (const auto& base : type->bases())
			if (conforms(base.getType()->getAsCXXRecordDecl(), role)) return true;
		return false;
	}

	class ViewConsumer final : public ASTConsumer
	{
		CompilerInstance& compiler;

		void error(SourceLocation at, llvm::StringRef reason) const
		{
			auto& diagnostics = compiler.getDiagnostics();
			diagnostics.Report(at, diagnostics.getCustomDiagID(DiagnosticsEngine::Error, "%0")) << reason;
		}

		// Follow only value-preserving casts, not arbitrary calls that may
		// consume a closure immediately and return a different one.
		static const Expr* source(const Expr* expr)
		{
			for (;;)
			{
				expr = expr->IgnoreUnlessSpelledInSource();
				if (auto* cast = dyn_cast<CastExpr>(expr); cast && cast->getCastKind() == CK_NoOp)
				{
					expr = cast->getSubExpr();
					continue;
				}
				auto* call = dyn_cast<CallExpr>(expr);
				if (!call || call->getNumArgs() != 1) return expr;
				switch (call->getBuiltinCallee())
				{
				case Builtin::BImove:
				case Builtin::BImove_if_noexcept:
				case Builtin::BIforward:
				case Builtin::BIforward_like:
				case Builtin::BIas_const: expr = call->getArg(0); break;
				default: return expr;
				}
			}
		}

		// A reference to a host returned by reference need not borrow the
		// stack. Follow aliases to known storage, including init-captures.
		void checkBorrow(const Expr* expr, SourceLocation at, bool view) const
		{
			llvm::SmallPtrSet<const Expr*, 8> seen;
			while (expr && seen.insert(expr).second)
			{
				expr = source(expr);
				if (view && isa<CXXThisExpr>(expr))
					return error(at, "retained action borrows a temporary view; capture its model by value");
				if (expr->isPRValue() && !expr->isTypeDependent())
					return error(at, "retained action borrows a local temporary; capture it by value");
				if (auto* member = dyn_cast<MemberExpr>(expr))
				{
					if (member->isArrow() && !isa<CXXThisExpr>(source(member->getBase()))) return;
					expr = member->getBase();
					continue;
				}
				auto* ref = dyn_cast<DeclRefExpr>(expr);
				if (!ref) return;
				auto* decl = ref->getDecl();
				if (auto* binding = dyn_cast<BindingDecl>(decl)) decl = binding->getDecomposedDecl();
				auto* local = dyn_cast<VarDecl>(decl);
				if (!local || !local->hasLocalStorage()) return;
				if (!local->getType()->isReferenceType())
					return error(at, "retained action borrows a local variable; capture it by value");
				expr = local->getInit();
			}
		}

		// Only follow values flowing into a retained parameter. Borrowing in
		// an immediate builder or an unrelated initializer remains legal.
		void checkCallback(const Expr* argument, bool view) const
		{
			llvm::SmallPtrSet<const Expr*, 16> seen;
			std::vector<const Expr*> pending{argument};
			while (!pending.empty())
			{
				auto* expr = source(pending.back());
				pending.pop_back();
				if (!seen.insert(expr).second) continue;
				if (auto* ref = dyn_cast<DeclRefExpr>(expr))
				{
					auto* var = dyn_cast<VarDecl>(ref->getDecl());
					if (var && var->hasLocalStorage() && var->hasInit()) pending.push_back(var->getInit());
				}
				else if (auto* choice = dyn_cast<ConditionalOperator>(expr))
				{
					pending.push_back(choice->getTrueExpr());
					pending.push_back(choice->getFalseExpr());
				}
				else if (auto* wrapper = dyn_cast<CXXConstructExpr>(expr); wrapper && wrapper->getNumArgs() == 1)
					pending.push_back(wrapper->getArg(0));
				else if (auto* lambda = dyn_cast<LambdaExpr>(expr))
				{
					auto init = lambda->capture_init_begin();
					for (const auto& capture : lambda->captures())
					{
						auto* value = *init++;
						if (view && capture.getCaptureKind() == LCK_This)
							error(capture.getLocation(),
								"retained action borrows a temporary view; capture its model by value");
						if (!capture.capturesVariable()) continue;
						if (capture.getCaptureKind() == LCK_ByRef)
						{
							auto* var = dyn_cast<VarDecl>(capture.getCapturedVar());
							if (var && var->hasLocalStorage() && !var->getType()->isReferenceType())
								error(capture.getLocation(),
									"retained action borrows a local variable; capture it by value");
							else if (value) checkBorrow(value, capture.getLocation(), view);
						}
						else if (value) pending.push_back(value);
					}
				}
				else if (view && isa<CXXThisExpr>(expr))
					error(expr->getExprLoc(), "retained action borrows a temporary view; capture its model by value");
				else if (auto* op = dyn_cast<UnaryOperator>(expr); op && op->getOpcode() == UO_AddrOf)
					checkBorrow(op->getSubExpr(), op->getExprLoc(), view);
			}
		}

		void checkArguments(const FunctionDecl* fn, const Expr* const* args, unsigned count, bool view) const
		{
			if (!fn) return;
			for (unsigned i = 0; i < std::min(count, fn->getNumParams()); ++i)
				if (marked(fn->getParamDecl(i), Role::retained)) checkCallback(args[i], view);
		}

		void checkCalls(const Stmt* stmt, bool view) const
		{
			if (!stmt) return;
			if (auto* call = dyn_cast<CallExpr>(stmt))
			{
				auto* fn = call->getDirectCallee();
				// An operator call includes its implicit object in the AST arguments.
				auto* method = dyn_cast_or_null<CXXMethodDecl>(fn);
				unsigned skip = isa<CXXOperatorCallExpr>(call) && method && method->isImplicitObjectMemberFunction();
				if (call->getNumArgs() > skip)
					checkArguments(fn, call->getArgs() + skip, call->getNumArgs() - skip, view);
			}
			else if (auto* call = dyn_cast<CXXConstructExpr>(stmt))
				checkArguments(call->getConstructor(), call->getArgs(), call->getNumArgs(), view);
			else if (auto* declarations = dyn_cast<DeclStmt>(stmt))
				for (auto* local : declarations->decls())
					if (isa<CXXRecordDecl>(local)) visit(local);
			for (auto* child : stmt->children()) checkCalls(child, view);
		}

		void visit(const Decl* declaration, bool view = false) const
		{
			if (declaration->isImplicit() ||
				!compiler.getSourceManager().isWrittenInMainFile(declaration->getLocation()))
				return;
			if (auto* function = dyn_cast<FunctionDecl>(declaration))
			{
				if (!function->doesThisDeclarationHaveABody() || function->isInvalidDecl()) return;
				auto* method = dyn_cast<CXXMethodDecl>(function);
				if (method && !view) view = conforms(method->getParent(), Role::view);
				if (!view && marked(function, Role::mountedStorage))
					error(function->getLocation(), "mounted properties require a View");
				bool body = view && function->getIdentifier() && function->getName() == retinue::ui::dialect::entry &&
				            function->getNumParams() == 0;
				if (body && (!method || !method->isConst()))
					error(function->getLocation(), "view body() must be const");
				if (body || marked(function, Role::builder))
				{
					auto result = function->getReturnType();
					if (!result->isDependentType() && !conforms(result->getAsCXXRecordDecl(), Role::content))
						error(function->getLocation(), "a view builder must produce view content");
				}
				checkCalls(function->getBody(), view);
			}
			else if (auto* record = dyn_cast<CXXRecordDecl>(declaration))
			{
				if (!record->isCompleteDefinition() || record->isLambda()) return;
				bool isView = conforms(record, Role::view);
				for (auto* child : record->decls()) visit(child, isView);
			}
			else if (auto* wrapper = dyn_cast<TemplateDecl>(declaration)) visit(wrapper->getTemplatedDecl(), view);
			else if (isa<NamespaceDecl, ExportDecl>(declaration))
			{
				for (auto* child : cast<DeclContext>(declaration)->decls()) visit(child);
			}
			else if (view && marked(declaration, Role::ownedStorage))
				error(declaration->getLocation(),
					"a transient view cannot own an observable model property; pass a binding or use mounted state");
		}

	public:
		explicit ViewConsumer(CompilerInstance& compiler) : compiler(compiler) {}

		bool HandleTopLevelDecl(DeclGroupRef group) override
		{
			if (!compiler.getDiagnostics().hasErrorOccurred())
				for (auto* declaration : group) visit(declaration);
			return true;
		}
	};

	class ViewPlugin final : public PluginASTAction
	{
		std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance& ci, llvm::StringRef) override
		{
			return std::make_unique<ViewConsumer>(ci);
		}
		bool ParseArgs(const CompilerInstance&, const std::vector<std::string>&) override
		{
			return true;
		}
		ActionType getActionType() override
		{
			return AddBeforeMainAction;
		}
	};

	FrontendPluginRegistry::Add<ViewPlugin> install(
		"retinue-view-sema", "check typed view declarations and retained actions");
} // namespace

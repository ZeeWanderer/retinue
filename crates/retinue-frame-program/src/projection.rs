use super::{Port, Program, Stage, compile};
use proc_macro2::TokenStream;
use quote::{format_ident, quote};
use std::collections::BTreeMap;
use syn::{
    Error, Expr, FnArg, Ident, ItemFn, Pat, Result, ReturnType, Stmt, Type,
    visit_mut::{self, VisitMut},
};

// The projection language is straight-line, immutable Rust. Arbitrary Rust
// belongs in regular leaf functions; only their explicit inputs are tracked.
// Reject opaque syntax rather than silently overlooking a capture in a macro,
// closure, binding pattern, or early return.
struct Reads<'a> {
    known: &'a BTreeMap<String, (Type, bool)>,
    used: Vec<Ident>,
    error: Option<Error>,
}
impl VisitMut for Reads<'_> {
    fn visit_expr_mut(&mut self, e: &mut Expr) {
        match e {
            Expr::Path(p) if p.qself.is_none() && p.path.get_ident().is_some() => {
                let name = p.path.get_ident().unwrap();
                if let Some((_, input)) = self.known.get(&name.to_string()) {
                    if !self.used.contains(name) {
                        self.used.push(name.clone());
                    }
                    // A retained local is borrowed for this producer, but its
                    // original value type (including method dispatch) must hold.
                    if !input {
                        *e = syn::parse_quote!((*#name));
                    }
                }
                return;
            }
            Expr::Struct(s) => {
                for f in &mut s.fields {
                    f.colon_token.get_or_insert_with(Default::default);
                }
            }
            Expr::Reference(r) if r.mutability.is_some() => {
                self.error = Some(Error::new_spanned(
                    r,
                    "frame resources may only be borrowed immutably",
                ));
                return;
            }
            Expr::Path(_)
            | Expr::Field(_)
            | Expr::Call(_)
            | Expr::MethodCall(_)
            | Expr::Reference(_)
            | Expr::Tuple(_)
            | Expr::Array(_)
            | Expr::Binary(_)
            | Expr::Cast(_)
            | Expr::Index(_)
            | Expr::Lit(_)
            | Expr::Paren(_)
            | Expr::Group(_)
            | Expr::Unary(_) => (),
            _ => {
                self.error = Some(Error::new_spanned(
                    e,
                    "move control flow, macros or opaque operations into a pure function with explicit inputs",
                ));
                return;
            }
        }
        visit_mut::visit_expr_mut(self, e);
    }
}
fn binding(p: &Pat) -> Result<Ident> {
    match p {
        Pat::Ident(i) if i.by_ref.is_none() && i.mutability.is_none() && i.subpat.is_none() => {
            Ok(i.ident.clone())
        }
        _ => Err(Error::new_spanned(p, "expected a single immutable binding")),
    }
}
pub(super) fn expand(name: Ident, item: ItemFn) -> Result<TokenStream> {
    let sig = &item.sig;
    if sig.asyncness.is_some()
        || sig.unsafety.is_some()
        || sig.abi.is_some()
        || sig.variadic.is_some()
        || !sig.generics.params.is_empty()
        || sig.generics.where_clause.is_some()
    {
        return Err(Error::new_spanned(
            sig,
            "expected a non-generic synchronous Rust projection",
        ));
    }
    let ReturnType::Type(_, output_type) = &sig.output else {
        return Err(Error::new_spanned(
            sig,
            "expected an explicit publication type",
        ));
    };
    let mut known = BTreeMap::new();
    let mut inputs = vec![];
    for arg in &sig.inputs {
        let FnArg::Typed(arg) = arg else {
            return Err(Error::new_spanned(arg, "expected a borrowed frame input"));
        };
        let Type::Reference(r) = &*arg.ty else {
            return Err(Error::new_spanned(
                arg,
                "frame inputs must be shared references",
            ));
        };
        if r.mutability.is_some() {
            return Err(Error::new_spanned(arg, "frame input must be immutable"));
        }
        let id = binding(&arg.pat)?;
        let ty = (*r.elem).clone();
        if known.insert(id.to_string(), (ty.clone(), true)).is_some() {
            return Err(Error::new_spanned(id, "duplicate frame input"));
        }
        inputs.push(Port { name: id, ty });
    }
    let Some((Stmt::Expr(result, None), locals)) = item.block.stmts.split_last() else {
        return Err(Error::new_spanned(
            &item.block,
            "expected a final frame expression",
        ));
    };
    let output = format_ident!("__published_frame");
    let mut producers = vec![];
    let mut stages = vec![];
    let mut add = |id: Ident, ty: Type, mut expression: Expr| -> Result<()> {
        if known.contains_key(&id.to_string()) {
            return Err(Error::new_spanned(id, "shadowed frame resource"));
        }
        let mut reads = Reads {
            known: &known,
            used: vec![],
            error: None,
        };
        reads.visit_expr_mut(&mut expression);
        if let Some(e) = reads.error {
            return Err(e);
        }
        let reads = reads.used;
        let args = reads.iter().map(|r| {
            let ty = &known[&r.to_string()].0;
            quote!(#r: &#ty)
        });
        let helper = format_ident!("__compute_{}", id);
        producers.push(quote!(fn #helper(#(#args),*)->#ty {#expression}));
        known.insert(id.to_string(), (ty.clone(), false));
        stages.push(Stage {
            port: Port { name: id, ty },
            op: syn::parse_quote!(Self::#helper),
            reads,
        });
        Ok(())
    };
    for stmt in locals {
        let Stmt::Local(local) = stmt else {
            return Err(Error::new_spanned(
                stmt,
                "expected a typed local or the final expression",
            ));
        };
        let Pat::Type(p) = &local.pat else {
            return Err(Error::new_spanned(
                local,
                "retained local needs a value type",
            ));
        };
        let Some(init) = &local.init else {
            return Err(Error::new_spanned(local, "expected a resource initializer"));
        };
        if !local.attrs.is_empty() || init.diverge.is_some() {
            return Err(Error::new_spanned(
                local,
                "conditional local declarations are not supported",
            ));
        }
        add(binding(&p.pat)?, (*p.ty).clone(), (*init.expr).clone())?;
    }
    add(output.clone(), (**output_type).clone(), result.clone())?;
    let graph = compile(Program {
        vis: item.vis.clone(),
        name: name.clone(),
        inputs,
        stages,
        output,
    })?;
    Ok(quote!(#item #graph impl #name {#(#producers)*}))
}

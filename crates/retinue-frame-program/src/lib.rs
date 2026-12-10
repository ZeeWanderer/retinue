//! Compile a single demanded resource and its transitive producers. Each stage
//! borrows the values it declares; the published output may be borrowed until
//! the next edit. No runtime names, edges, type erasure or graph construction.
use proc_macro2::TokenStream;
use quote::{format_ident, quote};
use std::collections::{BTreeMap, BTreeSet};
use syn::{
    Error, Ident, Path, Result, Token, Type, Visibility,
    parse::{Parse, ParseStream},
    parse_macro_input,
};
mod projection;

/// Compile a pure authored projection into a persistent demanded result. The
/// original Rust function remains the independently executable eager version.
#[proc_macro_attribute]
pub fn frame_projection(
    target: proc_macro::TokenStream,
    item: proc_macro::TokenStream,
) -> proc_macro::TokenStream {
    let name = parse_macro_input!(target as Ident);
    let item = parse_macro_input!(item as syn::ItemFn);
    projection::expand(name, item)
        .unwrap_or_else(Error::into_compile_error)
        .into()
}

struct Backend {
    path: Path,
    inputs: Option<Type>,
}

/// Also compile an authored helper function (including helpers returning opaque
/// bodies). Only the lowering vocabulary and concrete return type are replaced.
#[proc_macro_attribute]
pub fn lower_body(
    target: proc_macro::TokenStream,
    item: proc_macro::TokenStream,
) -> proc_macro::TokenStream {
    struct Alternate(Path, Ident);
    impl Parse for Alternate {
        fn parse(input: ParseStream) -> Result<Self> {
            let path = input.parse()?;
            input.parse::<Token![=>]>()?;
            Ok(Self(path, input.parse()?))
        }
    }
    let Alternate(backend, name) = parse_macro_input!(target as Alternate);
    let source = parse_macro_input!(item as syn::Item);
    if let syn::Item::Impl(original) = &source {
        let Some(method) = original.items.iter().find_map(|item| match item {
            syn::ImplItem::Fn(m) if m.sig.ident == "body" => Some(m),
            _ => None,
        }) else {
            return Error::new_spanned(original, "expected an authored body")
                .into_compile_error()
                .into();
        };
        let ty = &original.self_ty;
        let (generics, _, where_clause) = original.generics.split_for_impl();
        let body = &method.block;
        return quote! {
            #original
            impl #generics #ty #where_clause {
                pub(crate) fn #name(&self)->#backend::Element {
                    use #backend::*;
                    #body
                }
            }
        }
        .into();
    }
    let syn::Item::Fn(original) = source else {
        return Error::new_spanned(source, "expected a view or helper function")
            .into_compile_error()
            .into();
    };
    let mut sig = original.sig.clone();
    sig.ident = name;
    sig.output = syn::parse_quote!(-> #backend::Element);
    let body = &original.block;
    let vis = &original.vis;
    quote! {
        #original
        #vis #sig {
            use #backend::*;
            #body
        }
    }
    .into()
}
impl Parse for Backend {
    fn parse(s: ParseStream) -> Result<Self> {
        let path = s.parse()?;
        let inputs = if s.peek(Token![=>]) {
            s.parse::<Token![=>]>()?;
            Some(s.parse()?)
        } else {
            None
        };
        Ok(Self { path, inputs })
    }
}

/// Compile the same context-free authored expression for another typed backend.
/// Its vocabulary is resolved by Rust; a missing layout primitive is a compile
/// error, never an implicit fallback to the stock layout runtime.
#[proc_macro_attribute]
pub fn lower_with(
    target: proc_macro::TokenStream,
    item: proc_macro::TokenStream,
) -> proc_macro::TokenStream {
    let Backend {
        path: target,
        inputs,
    } = parse_macro_input!(target as Backend);
    let original = parse_macro_input!(item as syn::ItemImpl);
    let Some(method) = original.items.iter().find_map(|m| match m {
        syn::ImplItem::Fn(f) if f.sig.ident == "body" => Some(f),
        _ => None,
    }) else {
        return Error::new_spanned(original, "expected an authored body")
            .into_compile_error()
            .into();
    };
    if !matches!(method.sig.inputs.iter().nth(1), Some(syn::FnArg::Typed(arg)) if matches!(&*arg.pat, syn::Pat::Wild(_)))
    {
        return Error::new_spanned(&method.sig, "this lowering requires a context-free body")
            .into_compile_error()
            .into();
    }
    let ty = inputs.as_ref().unwrap_or(&original.self_ty);
    let (generics, _, constraints) = original.generics.split_for_impl();
    let body = &method.block;
    quote! {
        #original
        impl #generics #target::Authored for #ty #constraints {
            fn lower(&self) -> impl #target::Node + '_ {
                use #target::*;
                #body
            }
        }
    }
    .into()
}

struct Port {
    name: Ident,
    ty: Type,
}
struct Stage {
    port: Port,
    op: Path,
    reads: Vec<Ident>,
}
struct Program {
    vis: Visibility,
    name: Ident,
    inputs: Vec<Port>,
    stages: Vec<Stage>,
    output: Ident,
}

fn compile(p: Program) -> Result<TokenStream> {
    let Program {
        name,
        vis,
        inputs,
        stages,
        output,
    } = p;
    let mut producers = BTreeMap::new();
    for (port, producer) in inputs
        .iter()
        .map(|p| (p, None))
        .chain(stages.iter().enumerate().map(|(i, s)| (&s.port, Some(i))))
    {
        if producers.insert(port.name.to_string(), producer).is_some() {
            return Err(Error::new_spanned(&port.name, "duplicate frame resource"));
        }
    }
    let Some(&Some(root)) = producers.get(&output.to_string()) else {
        return Err(Error::new_spanned(
            output,
            "publish must name a produced resource",
        ));
    };
    // Postorder from the publication root is also the execution priority: all
    // newly dirtied consumers occur strictly after the stage currently running.
    fn visit(
        i: usize,
        stages: &[Stage],
        producers: &BTreeMap<String, Option<usize>>,
        marks: &mut [u8],
        order: &mut Vec<usize>,
    ) -> Result<()> {
        if marks[i] == 2 {
            return Ok(());
        }
        if marks[i] == 1 {
            return Err(Error::new_spanned(
                &stages[i].port.name,
                "cyclic resource dependency",
            ));
        }
        marks[i] = 1;
        for dep in &stages[i].reads {
            match producers.get(&dep.to_string()) {
                None => return Err(Error::new_spanned(dep, "unknown resource")),
                Some(Some(j)) => visit(*j, stages, producers, marks, order)?,
                Some(None) => (),
            }
        }
        marks[i] = 2;
        order.push(i);
        Ok(())
    }
    let mut order = vec![];
    let mut marks = vec![0; stages.len()];
    visit(root, &stages, &producers, &mut marks, &mut order)?;
    if let Some(i) = marks.iter().position(|&v| v != 2) {
        return Err(Error::new_spanned(
            &stages[i].port.name,
            "stage not used by published resource",
        ));
    }
    let mut consumers: BTreeMap<String, BTreeSet<usize>> = BTreeMap::new();
    for (index, &i) in order.iter().enumerate() {
        for dep in &stages[i].reads {
            consumers.entry(dep.to_string()).or_default().insert(index);
        }
    }
    let enqueue = |res: &Ident| {
        let mut words = BTreeMap::<usize, u64>::new();
        for &index in consumers.get(&res.to_string()).into_iter().flatten() {
            *words.entry(index / 64).or_default() |= 1 << (index % 64);
        }
        let masks = words
            .iter()
            .map(|(w, m)| quote! { self.pending[#w] |= #m; });
        quote! { #(#masks)* }
    };
    let slot = |id: &Ident| format_ident!("slot_{}", id);
    let outs: Vec<_> = stages.iter().map(|s| slot(&s.port.name)).collect();
    let output_field = &outs[root];
    let output_ty = &stages[root].port.ty;
    let out_types = stages.iter().map(|s| &s.port.ty);
    let args: Vec<_> = inputs.iter().map(|p| &p.name).collect();
    let tys = inputs.iter().map(|p| &p.ty);
    let fields: Vec<_> = args.iter().map(|id| slot(id)).collect();
    let types = tys.clone();
    let setters = inputs.iter().map(|p| {
        let f = slot(&p.name);
        let setter = format_ident!("set_{}", p.name);
        let ty = &p.ty;
        let notify = enqueue(&p.name);
        quote! { #vis fn #setter(&mut self, value: #ty) {
            if self.#f != value { self.#f = value; #notify }
        } }
    });
    let arms = order.iter().enumerate().map(|(index, &i)| {
        let stage = &stages[i];
        let cell = &outs[i];
        let op = &stage.op;
        let reads = stage.reads.iter().map(|r| {
            let f = slot(r);
            if producers[&r.to_string()].is_some() {
                quote! { self.#f.as_ref().unwrap() }
            } else {
                quote! { &self.#f }
            }
        });
        let publish = if i == root {
            quote! { self.#cell = Some(value); }
        } else {
            let notify = enqueue(&stage.port.name);
            quote! { if self.#cell.as_ref() != Some(&value) { self.#cell = Some(value); #notify } }
        };
        quote! { #index => { let value = #op(#(#reads),*); #publish } }
    });
    let n = order.len();
    let words = n.div_ceil(64);
    let initial = (0..words).map(|w| u64::MAX >> (64 - (n - 64 * w).min(64)));
    Ok(quote! {
        #vis struct #name {
            #(#fields: #tys,)* #(#outs: Option<#out_types>,)* pending: [u64; #words],
        }
        impl #name {
            #vis fn new(#(#args: #types),*) -> Self {
                Self { #(#fields: #args,)* #(#outs: None,)* pending: [#(#initial),*] }
            }
            #(#setters)*
            #vis fn resolve(&mut self) -> (&#output_ty, usize) {
                let mut ran = 0;
                for word in 0..#words {
                    while self.pending[word] != 0 {
                        let index = self.pending[word].trailing_zeros() as usize + 64 * word;
                        self.pending[word] &= self.pending[word] - 1;
                        match index { #(#arms,)* _ => unreachable!() }
                        ran += 1;
                    }
                }
                (self.#output_field.as_ref().unwrap(), ran)
            }
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn opaque_and_ambiguous_projections_fail_at_compile_time() {
        for (body, expected) in [
            ("let v: i32 = *x; let v: i32 = v + 1; v", "shadowed"),
            ("let v: i32 = *x; *x", "not used"),
            ("let v = *x; v", "needs a value type"),
            ("opaque!(x)", "explicit inputs"),
            ("{ let x = 0; x }", "explicit inputs"),
            ("*(&mut *x)", "immutably"),
        ] {
            let item = syn::parse_str(&format!("fn frame(x: &i32) -> i32 {{ {body} }}")).unwrap();
            let error = projection::expand(format_ident!("Compiled"), item).unwrap_err();
            assert!(error.to_string().contains(expected), "{body}: {error}");
        }
    }
}

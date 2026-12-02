use super::{
    Body, Compiler, NodeSchema, Resolution, Select, ViewContext,
    compiler::{First, Second},
};
use crate::{
    environment::Environment,
    input::InputOptions,
    ir::{Kind, Local, Property, Result, Value},
    runtime::ViewId,
};

pub(super) fn environment<C: Body, F: FnOnce(&Environment) + 'static>(
    content: C,
    provide: F,
) -> impl Body {
    EnvironmentScope {
        content,
        provide: move |cx: &mut ViewContext<'_>| {
            let parent = cx.environment;
            let scope = cx.owned_property::<F, _>("environment", || parent.child());
            provide(&scope);
            scope
        },
    }
}

pub(super) fn transaction<C: Body, F: Fn(&mut crate::state::Transaction) + 'static>(
    content: C,
    edit: F,
) -> impl Body {
    use std::{cell::RefCell, rc::Rc};
    EnvironmentScope {
        content,
        provide: move |cx: &mut ViewContext<'_>| {
            let parent = cx.environment;
            let mut edit = Some(edit);
            // Independent row owners retain this scope. Refresh the capture, not its identity.
            let (scope, rule) = cx.owned_property::<F, _>("transaction", || {
                let rule = Rc::new(RefCell::new(edit.take().unwrap()));
                let reader = rule.clone();
                (parent.transaction_scope(move |t| reader.borrow()(t)), rule)
            });
            if let Some(edit) = edit {
                rule.replace(edit);
            }
            scope
        },
    }
}

struct EnvironmentScope<C, F> {
    content: C,
    provide: F,
}

impl<C: Body, F: FnOnce(&mut ViewContext<'_>) -> Environment + 'static> Body
    for EnvironmentScope<C, F>
{
    super::presence::forward_transition!(C, content);
    type Values = C::Values;
    const SCHEMA: NodeSchema = NodeSchema {
        kind: Kind::Group,
        children: &[C::SCHEMA],
    };
    const NODES: usize = 1 + C::NODES;
    const BACKGROUND_TARGET: Option<Local> = match C::BACKGROUND_TARGET {
        Some(Local(index)) => Some(Local(index + 1)),
        None => None,
    };

    fn bind<P: 'static, S: Select<P, Value = Self::Values>>(compiler: &mut Compiler<P>) {
        compiler.node();
        C::bind::<P, S>(compiler);
    }

    fn resolve(
        self,
        context: &mut ViewContext<'_>,
        id: ViewId,
        resolution: &mut Resolution<'_>,
    ) -> Result<Self::Values> {
        context.scoped(id, |context| {
            let environment = (self.provide)(context);
            context.with_scope(id, &environment, |context| {
                self.content.resolve(context, ViewId(id.0 + 1), resolution)
            })
        })
    }
}

pub struct InputScope<C> {
    content: C,
    options: InputOptions,
    enabled: bool,
}

impl<C> InputScope<C> {
    pub(super) fn new(content: C, options: InputOptions) -> Self {
        Self {
            content,
            options,
            enabled: true,
        }
    }

    pub fn enabled(mut self, enabled: bool) -> Self {
        self.enabled = enabled;
        self
    }
}

impl<C: Body> Body for InputScope<C> {
    super::presence::forward_transition!(C, content);
    type Values = ((bool, InputOptions), C::Values);
    const SCHEMA: NodeSchema = NodeSchema {
        kind: Kind::Group,
        children: &[C::SCHEMA],
    };
    const NODES: usize = 1 + C::NODES;
    const BACKGROUND_TARGET: Option<Local> = match C::BACKGROUND_TARGET {
        Some(Local(index)) => Some(Local(index + 1)),
        None => None,
    };

    fn bind<P: 'static, S: Select<P, Value = Self::Values>>(compiler: &mut Compiler<P>) {
        let node = compiler.node();
        compiler.bind::<First<S>>(node, Property::Input, |(enabled, options), _, _| {
            Value::Input {
                enabled: *enabled,
                options: Some(options.clone()),
            }
        });
        C::bind::<P, Second<S>>(compiler);
    }

    fn resolve(
        self,
        context: &mut ViewContext<'_>,
        id: ViewId,
        resolution: &mut Resolution<'_>,
    ) -> Result<Self::Values> {
        Ok((
            (self.enabled, self.options),
            self.content
                .resolve(context, ViewId(id.0 + 1), resolution)?,
        ))
    }
}

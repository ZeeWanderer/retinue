use super::*;

impl InstanceGraph {
    /// A subsequence of one published outlet cannot reparent a survivor or introduce a cycle.
    pub(super) fn removal_topology(&self) -> Result<Option<Topology>> {
        if self.topology_unpublished
            || self.pending_root.is_some_and(|root| root != self.root)
            || self.pending_links.len() != 1
        {
            return Ok(None);
        }
        let (&port, next) = self.pending_links.iter().next().unwrap();
        let Some(previous) = self.links.get(&port) else {
            return Ok(None);
        };
        if next.len() >= previous.len() || !self.active.contains(&port.owner) {
            return Ok(None);
        }
        // A bulk clear can leave less hierarchy to validate than to retire.
        let detached = previous.len() - next.len();
        if detached > next.len() {
            return Ok(None);
        }
        let mut survivors = next.iter().peekable();
        let mut removed = Vec::with_capacity(detached);
        for child in previous {
            if survivors.next_if(|candidate| *candidate == child).is_none() {
                removed.push(child.handle);
            }
        }
        if survivors.next().is_some() {
            return Ok(None);
        }
        let mut plan = Topology {
            root: self.root,
            active: self.active.clone(),
            affected: Set::default(),
            parent_changes: Vec::with_capacity(removed.len()),
            visited: 0,
        };
        while let Some(handle) = removed.pop() {
            plan.active.remove(&handle);
            plan.parent_changes.push((handle, None));
            for &local in self.pool(handle)?.outlets(handle)? {
                if let Some(children) = self.links.get(&Port {
                    owner: handle,
                    local,
                }) {
                    removed.extend(children.iter().map(|c| c.handle));
                }
            }
        }
        let mut ancestor = Some(port.owner);
        while let Some(handle) = ancestor {
            plan.affected.insert(handle);
            ancestor = self.parents.get(&handle).map(|parent| parent.instance);
        }
        plan.visited = plan.parent_changes.len() + plan.affected.len();
        Ok(Some(plan))
    }
}

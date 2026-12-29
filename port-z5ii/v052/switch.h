// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include "e7_subject_port_v0.h"
// The caller serializes switches and owns the prepared lifetime. Once
// mutation starts the only recovery source is the immutable factory ROM.
static inline int32_t af_switch(const E7SubjectPortV0 *p,E7Plan *plan,uint64_t deadline,
                                uint64_t recovery_deadline) {
    if (!e7_port_ok(p) || !plan || (plan->target!=E7_FACTORY && plan->target!=E7_SELECTED))
        return E7_REJECT;
    int32_t rc=p->reserve(p->ctx,plan);
    if (rc) return rc;
    E7Prepared *t=0;
    rc=p->prepare(p->ctx,plan,&t);
    if (rc) goto done;
    uint64_t health=0;
    rc=p->close_gate(p->ctx,t,deadline,&health);
    if (rc) goto release;
    E7Drain d={0};
    rc=p->drain(p->ctx,t,deadline,&d);
    if (!rc && !e7_drained(&d,health)) rc=E7_UNCERTAIN;
    if (rc) {
        if (plan->target==E7_SELECTED &&
            !p->commit(p->ctx,t,plan,health,E7_PREVIOUS,deadline)) goto release;
        goto isolate;
    }
    if (plan->target==E7_SELECTED) {
        uint32_t match=E7_UNPROVEN;
        rc=p->compare(p->ctx,t,deadline,&match);
        if (!rc && match==E7_DIFFERENT) rc=p->apply(p->ctx,t,deadline);
        else if (!rc && match!=E7_MATCH) rc=E7_UNCERTAIN;
        if (!rc) rc=p->verify(p->ctx,t,E7_SELECTED,deadline);
        if (!rc) rc=p->bind(p->ctx,t,E7_SELECTED,deadline);
        if (!rc) rc=p->commit(p->ctx,t,plan,health,E7_SELECTED,deadline);
        if (!rc) goto refresh;
        plan->stamp.activation++;
    }
    if (!p->restore_factory(p->ctx,t,recovery_deadline) &&
        !p->verify(p->ctx,t,E7_FACTORY,recovery_deadline) &&
        !p->bind(p->ctx,t,E7_FACTORY,recovery_deadline) &&
        !p->commit(p->ctx,t,plan,health,E7_FACTORY,recovery_deadline)) {
        deadline=recovery_deadline;
        goto refresh;
    }
isolate:
    p->isolate(p->ctx,plan->resources);
    rc=E7_UNCERTAIN;
    goto release;
refresh:
    // The Port keeps refresh pending for a worker retry on failure.
    (void)p->refresh(p->ctx,plan->stamp,deadline);
release:
    p->release(p->ctx,t);
done:
    p->unreserve(p->ctx,plan->resources);
    return rc;
}

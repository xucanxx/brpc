// Licensed to the Apache Software Foundation (ASF) under one
// or more contributor license agreements.  See the NOTICE file
// distributed with this work for additional information
// regarding copyright ownership.  The ASF licenses this file
// to you under the Apache License, Version 2.0 (the
// "License"); you may not use this file except in compliance
// with the License.  You may obtain a copy of the License at
//
//   http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing,
// software distributed under the License is distributed on an
// "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
// KIND, either express or implied.  See the License for the
// specific language governing permissions and limitations
// under the License.

#include "bthread/context.h"

#if defined(BTHREAD_CONTEXT_PLATFORM_windows_msvc)

#include <windows.h>
#include <stdlib.h>

// Windows has no inline assembly that could save/restore a continuation, so
// bthread contexts are implemented on top of the Windows Fiber API. Fibers give
// exactly what bthread needs: a cooperatively scheduled stack that can be
// resumed from any thread, which is required because bthreads are stolen
// between worker pthreads.
//
// Mapping to the libcontext contract:
//   bthread_make_fcontext()  -> CreateFiberEx()
//   bthread_jump_fcontext()  -> SwitchToFiber()
//   bthread_destroy_fcontext() -> DeleteFiber()
//
// Note that a fiber owns its own stack, therefore the (sp, size) pair passed to
// bthread_make_fcontext() is only used for its size; the memory itself is
// managed by Windows. bthread/stack.cpp records the size and skips the mmap.

extern "C" {

struct BAIDU_FIBER_CONTEXT {
    // Entry point of the bthread, invoked once when the fiber first runs.
    void (*fn)(intptr_t);
    // Argument handed to fn().
    intptr_t vp;
    // Handle returned by CreateFiberEx(), nullptr for a thread's root fiber.
    void* fiber;
    // False until the fiber has been switched to for the first time.
    bool started;
    // True only for the per-thread root fiber, which must never be deleted.
    bool root;
};

typedef struct BAIDU_FIBER_CONTEXT fiber_context_t;

// The fiber a thread's own code runs on. Created lazily by the first
// bthread_jump_fcontext() issued on the thread.
static __declspec(thread) fiber_context_t t_root_context;

// The fiber context that the current thread is running right now. Kept in
// sync by bthread_jump_fcontext() so that &from->context can be filled with
// the context being left behind.
static __declspec(thread) fiber_context_t* t_current_context = nullptr;

// Converting a thread to a fiber requires a conversion back, but brpc never
// gives a worker thread back to the OS before the process exits, so the
// conversion is intentionally left in place.

static fiber_context_t* root_context() {
    fiber_context_t* ctx = &t_root_context;
    if (ctx->fiber == nullptr) {
        void* root = nullptr;
        if (IsThreadAFiber()) {
            root = GetCurrentFiber();
        } else {
            root = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
        }
        if (root == nullptr) {
            // Without a fiber the thread can neither run nor be switched to.
            abort();
        }
        ctx->fn = nullptr;
        ctx->vp = 0;
        ctx->fiber = root;
        ctx->started = true;
        ctx->root = true;
    }
    return ctx;
}

static fiber_context_t* current_context() {
    if (t_current_context == nullptr) {
        t_current_context = root_context();
    }
    return t_current_context;
}

static VOID CALLBACK fiber_entry(LPVOID param) {
    fiber_context_t* ctx = static_cast<fiber_context_t*>(param);
    ctx->fn(ctx->vp);

    // Returning from a fiber entry point makes Windows terminate the owning
    // thread, which would silently kill a worker. bthreads must not reach here:
    // task_runner() only returns once it has switched back to the main stack.
    abort();
}

bthread_fcontext_t BTHREAD_CONTEXT_CALL_CONVENTION
bthread_make_fcontext(void* sp, size_t size, void (*fn)(intptr_t)) {
    (void)sp;  // the fiber allocates and owns its stack
    if (size < 4096) {
        size = 4096;
    }
    fiber_context_t* ctx = static_cast<fiber_context_t*>(malloc(sizeof(*ctx)));
    if (ctx == nullptr) {
        return nullptr;
    }
    ctx->fn = fn;
    ctx->vp = 0;
    ctx->started = false;
    ctx->root = false;
    // 0 means "use the default" for the commit size; the reservation grows on
    // demand up to `size`, the same lazy behaviour as mmap().
    ctx->fiber = CreateFiberEx(0, size, FIBER_FLAG_FLOAT_SWITCH,
                               fiber_entry, ctx);
    if (ctx->fiber == nullptr) {
        free(ctx);
        return nullptr;
    }
    return ctx;
}

intptr_t BTHREAD_CONTEXT_CALL_CONVENTION
bthread_jump_fcontext(bthread_fcontext_t* ofc, bthread_fcontext_t nfc,
                      intptr_t vp, bool preserve_fpu) {
    // Every fiber switch saves the floating point state, `preserve_fpu` is a
    // libcontext detail with no equivalent here.
    (void)preserve_fpu;

    fiber_context_t* from = current_context();
    // A null target means "the thread's own fiber", which is how the main
    // stack is represented (see MainStackClass in stack_inl.h).
    fiber_context_t* to = static_cast<fiber_context_t*>(nfc);
    if (to == nullptr) {
        to = root_context();
    }

    *ofc = from;
    if (to->fiber == from->fiber) {
        // Switching to the running fiber would block the thread forever.
        return vp;
    }
    if (!to->started) {
        to->started = true;
        to->vp = vp;
    }
    t_current_context = to;
    SwitchToFiber(to->fiber);
    // Reached when another fiber switches back to us. brpc ignores the value.
    return 0;
}

void BTHREAD_CONTEXT_CALL_CONVENTION
bthread_destroy_fcontext(bthread_fcontext_t* ofc) {
    fiber_context_t* ctx = static_cast<fiber_context_t*>(*ofc);
    *ofc = nullptr;
    if (ctx == nullptr || ctx->root) {
        return;
    }
    if (ctx->fiber != nullptr && ctx->fiber != GetCurrentFiber()) {
        DeleteFiber(ctx->fiber);
    }
    if (t_current_context == ctx) {
        // Should be impossible: the current fiber is never destroyed.
        t_current_context = nullptr;
    }
    free(ctx);
}

}  // extern "C"

#endif  // BTHREAD_CONTEXT_PLATFORM_windows_msvc

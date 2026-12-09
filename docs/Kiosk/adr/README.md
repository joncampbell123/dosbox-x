# Architecture decision records

Decisions that are hard to reverse, surprising without their context, and the result of a real trade-off. Each record says what was decided and why; read it before "fixing" the thing it describes.

| ADR | Decision | From |
|---|---|---|
| [0001](0001-single-crash-safe-fat-layer.md) | One crash-safe, journaled FAT layer for every write to a user's disk image | Phase 9 step 2 |
| [0002](0002-layering-core-services-ui-and-one-job-worker.md) | Core, services and UI in one direction (`host → db → services → ui`), with one job worker | Phase 9 step 3 |
| [0003](0003-appliance-desktop-gl-via-glvnd-egl-kmsdrm.md) | The appliance renders with desktop OpenGL through libglvnd and EGL on KMSDRM | Phase 9 step 6a |
| [0004](0004-unprivileged-session-with-root-eject-helper.md) | The appliance session runs unprivileged; a root helper does the unmounts | Phase 9 step 6b |

These were written after the fact (Phase 9 step 7, part 21) from the [Phase 9 plan](../Phase9_Hardening_Plan.md), the commits and the PR reviews. Options marked *reconstructed* were not recorded when the decision was made.

To add one: take the next number, name the file `NNNN-short-slug.md`, start with the title and a paragraph of context, decision and reason, and add **Considered options** or **Consequences** only when they say something the code does not.

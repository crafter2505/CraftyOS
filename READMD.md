# CraftyOS

**An independent operating system project built from the ground up.**

CraftyOS is an experimental x86-64 operating system developed with the long-term goal of building a capable, independent computing platform. The project focuses on understanding and implementing operating-system fundamentals, including boot processes, memory management, process execution, filesystems, system calls, and hardware interaction.

CraftyOS is an ongoing engineering project. Its architecture and subsystems are actively evolving as new functionality is implemented, tested, and refined.

---

## Project Goals

The long-term objectives of CraftyOS include:

- Developing a reliable and maintainable operating-system kernel.
- Supporting both BIOS and UEFI boot environments.
- Building a proper virtual memory and physical memory management architecture.
- Implementing process and thread management.
- Developing a functional userspace environment.
- Building native system libraries and system-call interfaces.
- Implementing filesystem infrastructure and device drivers.
- Establishing a foundation for a graphical user interface and a broader software ecosystem.

The priority is to build the underlying systems correctly rather than rush toward surface-level functionality.

## Architecture

CraftyOS is built around an x86-64 kernel with a modular organization.

The project separates kernel responsibilities into several subsystems:

| Subsystem | Responsibility |
|---|---|
| Bootloader | BIOS and UEFI boot support |
| Architecture | CPU-specific functionality and low-level assembly |
| Memory management | Physical and virtual memory management |
| Process management | Processes, threads, and execution contexts |
| System calls | Interface between userspace and the kernel |
| Filesystem | VFS and filesystem operations |
| Drivers | Hardware and device interaction |
| ELF loader | Loading executable programs |
| Userspace | User-mode programs and libraries |
| Tests | Kernel subsystem and functionality validation |

### Memory Management

Memory management is one of the central areas of ongoing development.

The kernel includes physical memory management, virtual address translation, page-table manipulation, and the beginnings of virtual memory area management.

Current development includes:

- Page-table management.
- Virtual-to-physical address translation.
- User and supervisor page permissions.
- NX page protection support where available.
- Anonymous memory mappings.
- Virtual memory area allocation and unmapping.
- Address-space creation and cloning.

A substantial architectural improvement is planned for this subsystem. The current implementation has exposed problems during address-space switching, making it necessary to revisit kernel mappings, stack accessibility, and the relationship between the VMM, VMA subsystem, and scheduler.

## Userspace

CraftyOS is being developed with a separation between kernel execution and user-mode programs.

The userspace interface includes:

- A system-call interface.
- A userspace library.
- File-related operations.
- Process termination and execution support.
- Memory-mapping interfaces.
- Terminal control interfaces.

The userspace API is maintained under `include/uapi/craftyos/`.

## Filesystem

CraftyOS includes a Virtual Filesystem layer intended to provide a common interface for filesystem operations.

Current development covers file operations, permissions, and integration with userspace system calls.

The filesystem subsystem is being expanded alongside the userspace environment.

## Executable Loading

CraftyOS includes an ELF loading subsystem for loading executable programs into their intended memory layouts.

Executable loading, memory permissions, and userspace execution are active areas of development and testing.

## Testing

Testing is an important part of CraftyOS development.

The kernel contains tests for individual subsystems, including:

- Userspace memory access.
- User-mode fault handling.
- Filesystem operations.
- Filesystem permissions.
- File-related system calls.
- Virtual memory areas.
- Address-space cloning and isolation.

Tests are used to validate both functionality and interactions between subsystems. Passing individual tests does not necessarily mean the complete system is stable.

---

## Current Development Status

<badge color="warning">Active development · Experimental</badge>

CraftyOS is not yet a stable operating system for everyday use.

Current work is focused on expanding userspace functionality and strengthening the kernel's underlying architecture.

### Known issue: Address-space switching

The VMA test suite currently encounters a triple fault during address-space switching.

Several initial VMA checks pass, including:

- Rejection of writable and executable mappings.
- Verification of zero-filled anonymous pages.
- Rejection of unaligned unmapping addresses.

However, the system subsequently encounters a page fault while executing the address-space switching routine. A second page fault occurs during exception handling, ultimately resulting in a triple fault.

The available debugging evidence points toward a kernel stack accessibility problem following a CR3 transition. The complete root cause and required architectural changes are still under investigation.

### Planned memory-management improvements

Rather than applying a temporary workaround, the memory-management architecture is scheduled for a more substantial redesign.

The planned work includes:

1. Establishing consistent shared kernel mappings across process address spaces.
2. Reviewing bootstrap, kernel, interrupt, and syscall stack accessibility.
3. Introducing address-space-aware VMM operations.
4. Removing unnecessary CR3 switches from VMA operations.
5. Improving address-space creation, cloning, and destruction.
6. Reviewing scheduler and context-switch integration.
7. Expanding memory-management regression tests.

The objective is to resolve the underlying architectural weaknesses while strengthening the foundation for future operating-system development.

---

## Repository Structure

The project is organized around the following main directories:

```text
CraftyOS/
├── bootloader/
│   ├── BIOS/
│   └── UEFI/
├── include/
│   └── uapi/
│       └── craftyos/
├── kernel/
│   ├── arch/
│   ├── core/
│   ├── drivers/
│   ├── fs/
│   ├── lib/
│   ├── mm/
│   └── tests/
├── userland/
│   ├── bin/
│   └── lib/
├── Makefile
└── README.md
```

The repository structure may evolve as the operating system grows.

## Development Philosophy

CraftyOS is being developed with a focus on:

- **Correctness:** Understand and address the underlying causes of failures.
- **Modularity:** Keep kernel subsystems organized around clear responsibilities.
- **Independence:** Develop the operating system and its core infrastructure as an independent project.
- **Testing:** Validate implementations and investigate failures instead of assuming functionality works.
- **Long-term scalability:** Build foundations that can support increasingly sophisticated operating-system features.

## Roadmap

The long-term development direction includes:

- [✅] BIOS and UEFI boot support
- [✅] Initial kernel infrastructure
- [✅] Physical and virtual memory management foundations
- [✅] Process and userspace execution foundations
- [✅] Initial VFS and syscall infrastructure
- [❌] Complete and stabilize virtual memory management
- [❌] Strengthen process and thread management
- [❌] Expand filesystem support
- [❌] Improve device-driver infrastructure
- [❌] Expand userspace utilities and libraries
- [❌] Develop a graphical environment
- [❌] Establish a broader native software ecosystem

This roadmap represents the project's direction, not a guarantee of completion or a claim that every partially implemented subsystem is stable.

---

## Project Status

CraftyOS is an actively developed experimental operating system. Interfaces, architecture, and implementation details may change as development progresses.

**The current priority is strengthening the kernel foundation, particularly memory management and address-space architecture, before building further layers of functionality on top of it.**
# V-SENSE | Embedded Linux Virtual Sensor & Zero-Copy Driver Framework

V-SENSE is an Embedded Linux project demonstrating advanced kernel-space to user-space communication, featuring a custom character device driver with zero-copy `mmap()` support and an asynchronous event-driven profiling daemon.

## Features

- **Embedded Linux Platform**: Integrates seamlessly as an out-of-tree Yocto (`meta-vsense`) meta-layer, targeting QEMU ARM64.
- **Kernel Character Driver**: Implements standard POSIX file operations (`open`, `release`, `ioctl`).
- **Asynchronous Notifications**: Uses `poll`/wait queues in the kernel and `epoll` in user-space to wait for data without blocking.
- **Zero-Copy Streaming**: Utilizes `mmap()` to directly map kernel-allocated ring buffer pages into user-space, avoiding expensive memory copies (`copy_to_user`).
- **Profiling Daemon**: A systemd-managed daemon that evaluates throughput, calculates latency down to the microsecond, tracks packet drops, and monitors CPU utilization.

## Architecture

```mermaid
graph TD;
    subgraph Kernel Space
        Timer[Kernel Timer\nGenerates Fake IMU Data] -->|Writes| RingBuffer[(Kernel Ring Buffer)]
        Timer -->|Wakes Up| WaitQueue[Wait Queue]
        Driver[vsense.ko] -->|Manages| RingBuffer
        Driver -->|Handles| WaitQueue
    end
    
    subgraph User Space
        Daemon[vsensed\nUser-space Daemon] -->|ioctl| Driver
        Daemon -->|epoll_wait| WaitQueue
        RingBuffer -.->|mmap zero-copy| Daemon
    end
```

## Repository Structure

- `meta-vsense/conf/layer.conf`: Yocto layer configuration.
- `meta-vsense/recipes-kernel/vsense/`: Out-of-tree kernel module recipe and source (`vsense.c`).
- `meta-vsense/recipes-core/vsense/`: User-space profiling daemon recipe and source (`vsensed.c`).
- `meta-vsense/recipes-core/images/vsense-image.bb`: Custom minimal image recipe including systemd, our driver, and daemon.

## How to Build (Yocto)

To build this project, you need a Yocto Poky environment (e.g., `nanbield` or `scarthgap` release) set up on a Linux machine.

1. Source the Yocto build environment:
   ```bash
   source poky/oe-init-build-env build
   ```

2. Add this meta-layer to your `bblayers.conf`:
   ```bash
   bitbake-layers add-layer /path/to/v-sense/meta-vsense
   ```

3. Set your target machine in `local.conf` (e.g., QEMU ARM64):
   ```bash
   MACHINE ?= "qemuarm64"
   ```

4. Build the custom image:
   ```bash
   bitbake vsense-image
   ```

## Running & Testing (QEMU)

Boot the built image using QEMU:
```bash
runqemu qemuarm64
```

Once booted, log in as `root` (no password). 

1. **Check Driver**: Verify the driver is loaded and the device node exists.
   ```bash
   lsmod | grep vsense
   ls -l /dev/vsense0
   ```

2. **Check Daemon**: The `vsensed` daemon runs automatically via systemd. View its profiling output using `journalctl`:
   ```bash
   journalctl -u vsensed -f
   ```

   You should see output similar to:
   ```
   Starting V-SENSE Profiling Daemon...
   Listening for sensor events at 100 Hz (zero-copy mmap)...
   --- Profiling Report ---
   Throughput:  0.0019 MB/s
   Avg Latency: 12.34 us
   Drop Rate:   0 packets/sec
   [PROFILING] CPU stats - User: 120, Sys: 34, Idle: 4092
   ------------------------
   ```

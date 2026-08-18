#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/epoll.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#define VSENSE_DEV "/dev/vsense0"
#define RING_BUFFER_PAGES 4
#define PAGE_SIZE 4096
#define RING_BUFFER_SIZE (RING_BUFFER_PAGES * PAGE_SIZE)
#define MAX_EVENTS 10

/* IOCTL Commands */
#define VSENSE_MAGIC 'v'
#define VSENSE_IOC_SET_RATE _IOW(VSENSE_MAGIC, 1, int)
#define VSENSE_IOC_GET_RATE _IOR(VSENSE_MAGIC, 2, int)
#define VSENSE_IOC_RESET    _IO(VSENSE_MAGIC, 3)

struct vsense_data {
    uint64_t timestamp;
    int32_t accel_x;
    int32_t accel_y;
    int32_t accel_z;
    uint32_t packet_id;
};

void print_cpu_usage() {
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp) return;
    
    char buffer[256];
    if (fgets(buffer, sizeof(buffer), fp)) {
        unsigned long user, nice, system, idle;
        sscanf(buffer, "cpu %lu %lu %lu %lu", &user, &nice, &system, &idle);
        /* Very simple snapshot, real CPU usage requires delta over time */
        printf("[PROFILING] CPU stats - User: %lu, Sys: %lu, Idle: %lu\n", user, system, idle);
    }
    fclose(fp);
}

int main(int argc, char **argv) {
    int fd, epfd;
    struct epoll_event ev, events[MAX_EVENTS];
    void *map_base;
    int sample_rate = 1000; /* 1kHz */

    printf("Starting V-SENSE Profiling Daemon...\n");

    /* 1. Open Device */
    fd = open(VSENSE_DEV, O_RDWR);
    if (fd < 0) {
        perror("Failed to open " VSENSE_DEV);
        return EXIT_FAILURE;
    }

    /* 2. Configure via IOCTL */
    if (ioctl(fd, VSENSE_IOC_SET_RATE, &sample_rate) < 0) {
        perror("Failed to set sample rate");
    }
    ioctl(fd, VSENSE_IOC_RESET);

    /* 3. Zero-Copy mmap */
    map_base = mmap(NULL, RING_BUFFER_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map_base == MAP_FAILED) {
        perror("Failed to mmap");
        close(fd);
        return EXIT_FAILURE;
    }
    struct vsense_data *ring_buffer = (struct vsense_data *)map_base;
    uint32_t max_items = RING_BUFFER_SIZE / sizeof(struct vsense_data);
    uint32_t tail = 0;
    uint32_t expected_packet_id = 0;
    uint32_t dropped_packets = 0;

    /* 4. Setup epoll */
    epfd = epoll_create1(0);
    if (epfd < 0) {
        perror("epoll_create1 failed");
        return EXIT_FAILURE;
    }

    ev.events = EPOLLIN;
    ev.data.fd = fd;
    if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
        perror("epoll_ctl failed");
        return EXIT_FAILURE;
    }

    uint64_t total_bytes = 0;
    uint64_t total_latency_ns = 0;
    uint32_t processed_count = 0;
    
    struct timespec start_time, current_time;
    clock_gettime(CLOCK_MONOTONIC, &start_time);

    printf("Listening for sensor events at %d Hz (zero-copy mmap)...\n", sample_rate);

    /* 5. Event Loop */
    while (1) {
        int nfds = epoll_wait(epfd, events, MAX_EVENTS, 5000);
        
        if (nfds < 0) {
            perror("epoll_wait failed");
            break;
        } else if (nfds == 0) {
            printf("[WARN] epoll timeout, no data received for 5 seconds.\n");
            continue;
        }

        for (int n = 0; n < nfds; ++n) {
            if (events[n].data.fd == fd) {
                /* Process all new items since last tail */
                /* In a real implementation, we'd need a shared head pointer updated by kernel.
                   Since we just have a cyclic buffer, we search for newer packet IDs */
                
                while (ring_buffer[tail].packet_id >= expected_packet_id) {
                    struct vsense_data current_data = ring_buffer[tail];
                    
                    /* Detect Drops */
                    if (current_data.packet_id > expected_packet_id) {
                        dropped_packets += (current_data.packet_id - expected_packet_id);
                    }
                    expected_packet_id = current_data.packet_id + 1;

                    /* Latency Calculation */
                    struct timespec now;
                    clock_gettime(CLOCK_MONOTONIC, &now);
                    uint64_t now_ns = now.tv_sec * 1000000000ULL + now.tv_nsec;
                    uint64_t latency = now_ns - current_data.timestamp;
                    
                    total_latency_ns += latency;
                    total_bytes += sizeof(struct vsense_data);
                    processed_count++;

                    tail = (tail + 1) % max_items;
                    
                    /* Avoid infinite loop if reading faster than writing (unlikely here) */
                    if (ring_buffer[tail].packet_id < expected_packet_id) {
                        break;
                    }
                }
            }
        }

        /* Periodic Profiling Output (~1s) */
        clock_gettime(CLOCK_MONOTONIC, &current_time);
        double elapsed_sec = (current_time.tv_sec - start_time.tv_sec) +
                             (current_time.tv_nsec - start_time.tv_nsec) / 1e9;
                             
        if (elapsed_sec >= 1.0) {
            double throughput_mbps = (total_bytes / (1024.0 * 1024.0)) / elapsed_sec;
            double avg_latency_us = processed_count ? (total_latency_ns / (double)processed_count) / 1000.0 : 0;
            
            printf("--- Profiling Report ---\n");
            printf("Throughput:  %.4f MB/s\n", throughput_mbps);
            printf("Avg Latency: %.2f us\n", avg_latency_us);
            printf("Drop Rate:   %u packets/sec\n", dropped_packets);
            print_cpu_usage();
            printf("------------------------\n");
            
            /* Reset stats */
            total_bytes = 0;
            total_latency_ns = 0;
            processed_count = 0;
            dropped_packets = 0;
            clock_gettime(CLOCK_MONOTONIC, &start_time);
        }
    }

    munmap(map_base, RING_BUFFER_SIZE);
    close(fd);
    close(epfd);
    return 0;
}

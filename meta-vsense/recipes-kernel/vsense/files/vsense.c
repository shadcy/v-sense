#include <linux/module.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/poll.h>
#include <linux/wait.h>
#include <linux/timer.h>
#include <linux/mm.h>
#include <linux/jiffies.h>
#include <linux/io.h>
#include <linux/random.h>

#define VSENSE_MAJOR 0
#define VSENSE_NAME "vsense"
#define RING_BUFFER_PAGES 4
#define RING_BUFFER_SIZE (RING_BUFFER_PAGES * PAGE_SIZE)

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

struct vsense_dev {
    dev_t dev_num;
    struct cdev cdev;
    struct class *class;
    
    void *ring_buffer;       /* Kernel contiguous memory for mmap */
    size_t ring_size;
    
    uint32_t head;           /* Write index */
    uint32_t packet_counter;
    
    wait_queue_head_t wait_queue;
    bool data_ready;
    
    struct timer_list timer;
    int sample_rate_hz;
    
    struct mutex lock;
};

static struct vsense_dev *vdev;

/* Timer callback to simulate sensor data */
static void vsense_timer_func(struct timer_list *t)
{
    struct vsense_dev *dev = from_timer(dev, t, timer);
    struct vsense_data *buf = (struct vsense_data *)dev->ring_buffer;
    uint32_t max_items = dev->ring_size / sizeof(struct vsense_data);
    
    mutex_lock(&dev->lock);
    
    /* Generate fake IMU data */
    buf[dev->head].timestamp = ktime_get_ns();
    buf[dev->head].accel_x = (get_random_u32() % 2000) - 1000;
    buf[dev->head].accel_y = (get_random_u32() % 2000) - 1000;
    buf[dev->head].accel_z = 9800 + (get_random_u32() % 100) - 50; /* Gravity ~9.8m/s^2 */
    buf[dev->head].packet_id = dev->packet_counter++;
    
    dev->head = (dev->head + 1) % max_items;
    dev->data_ready = true;
    
    mutex_unlock(&dev->lock);
    
    /* Wake up user-space waiting in poll/epoll */
    wake_up_interruptible(&dev->wait_queue);
    
    /* Re-arm timer */
    mod_timer(&dev->timer, jiffies + msecs_to_jiffies(1000 / dev->sample_rate_hz));
}

static int vsense_open(struct inode *inode, struct file *file)
{
    file->private_data = vdev;
    return 0;
}

static int vsense_release(struct inode *inode, struct file *file)
{
    return 0;
}

static ssize_t vsense_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)
{
    /* Not typically used since we support zero-copy mmap, but provided for completeness */
    return -EINVAL;
}

static unsigned int vsense_poll(struct file *file, poll_table *wait)
{
    struct vsense_dev *dev = file->private_data;
    unsigned int mask = 0;

    poll_wait(file, &dev->wait_queue, wait);

    if (dev->data_ready) {
        mask |= POLLIN | POLLRDNORM;
        dev->data_ready = false; /* Reset for next read */
    }

    return mask;
}

static int vsense_mmap(struct file *file, struct vm_area_struct *vma)
{
    struct vsense_dev *dev = file->private_data;
    unsigned long size = vma->vm_end - vma->vm_start;
    unsigned long pfn;

    if (size > dev->ring_size)
        return -EINVAL;

    /* Get physical page frame number of the kernel ring buffer */
    pfn = virt_to_phys(dev->ring_buffer) >> PAGE_SHIFT;

    /* Map physical memory to user-space */
    if (remap_pfn_range(vma, vma->vm_start, pfn, size, vma->vm_page_prot))
        return -EAGAIN;

    return 0;
}

static long vsense_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct vsense_dev *dev = file->private_data;
    int new_rate;

    switch (cmd) {
    case VSENSE_IOC_SET_RATE:
        if (copy_from_user(&new_rate, (int __user *)arg, sizeof(int)))
            return -EFAULT;
        if (new_rate < 1 || new_rate > 1000)
            return -EINVAL;
        
        mutex_lock(&dev->lock);
        dev->sample_rate_hz = new_rate;
        mutex_unlock(&dev->lock);
        
        pr_info("VSENSE: Sample rate set to %d Hz\n", dev->sample_rate_hz);
        break;

    case VSENSE_IOC_GET_RATE:
        if (copy_to_user((int __user *)arg, &dev->sample_rate_hz, sizeof(int)))
            return -EFAULT;
        break;

    case VSENSE_IOC_RESET:
        mutex_lock(&dev->lock);
        dev->head = 0;
        dev->packet_counter = 0;
        memset(dev->ring_buffer, 0, dev->ring_size);
        mutex_unlock(&dev->lock);
        pr_info("VSENSE: Ring buffer reset\n");
        break;

    default:
        return -ENOTTY;
    }

    return 0;
}

static const struct file_operations vsense_fops = {
    .owner = THIS_MODULE,
    .open = vsense_open,
    .release = vsense_release,
    .read = vsense_read,
    .poll = vsense_poll,
    .mmap = vsense_mmap,
    .unlocked_ioctl = vsense_ioctl,
};

static int __init vsense_init(void)
{
    int ret;
    int dev_major = VSENSE_MAJOR;

    vdev = kzalloc(sizeof(struct vsense_dev), GFP_KERNEL);
    if (!vdev)
        return -ENOMEM;

    /* Allocate contiguous memory for ring buffer to allow mmap */
    vdev->ring_size = RING_BUFFER_SIZE;
    vdev->ring_buffer = (void *)__get_free_pages(GFP_KERNEL | __GFP_ZERO, get_order(vdev->ring_size));
    if (!vdev->ring_buffer) {
        kfree(vdev);
        return -ENOMEM;
    }

    /* Allocate character device region */
    ret = alloc_chrdev_region(&vdev->dev_num, 0, 1, VSENSE_NAME);
    if (ret < 0)
        goto err_free_pages;

    dev_major = MAJOR(vdev->dev_num);

    /* Initialize and add cdev */
    cdev_init(&vdev->cdev, &vsense_fops);
    vdev->cdev.owner = THIS_MODULE;
    ret = cdev_add(&vdev->cdev, vdev->dev_num, 1);
    if (ret < 0)
        goto err_unregister;

    /* Create sysfs class and device node */
    vdev->class = class_create(VSENSE_NAME);
    if (IS_ERR(vdev->class)) {
        ret = PTR_ERR(vdev->class);
        goto err_cdev_del;
    }

    device_create(vdev->class, NULL, vdev->dev_num, NULL, "vsense0");

    /* Initialize wait queue, mutex and timer */
    init_waitqueue_head(&vdev->wait_queue);
    mutex_init(&vdev->lock);
    
    vdev->sample_rate_hz = 100; /* Default 100Hz */
    timer_setup(&vdev->timer, vsense_timer_func, 0);
    mod_timer(&vdev->timer, jiffies + msecs_to_jiffies(1000 / vdev->sample_rate_hz));

    pr_info("VSENSE: Driver initialized successfully. Major: %d\n", dev_major);
    return 0;

err_cdev_del:
    cdev_del(&vdev->cdev);
err_unregister:
    unregister_chrdev_region(vdev->dev_num, 1);
err_free_pages:
    free_pages((unsigned long)vdev->ring_buffer, get_order(vdev->ring_size));
    kfree(vdev);
    return ret;
}

static void __exit vsense_exit(void)
{
    del_timer_sync(&vdev->timer);
    device_destroy(vdev->class, vdev->dev_num);
    class_destroy(vdev->class);
    cdev_del(&vdev->cdev);
    unregister_chrdev_region(vdev->dev_num, 1);
    free_pages((unsigned long)vdev->ring_buffer, get_order(vdev->ring_size));
    kfree(vdev);
    pr_info("VSENSE: Driver unloaded.\n");
}

module_init(vsense_init);
module_exit(vsense_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Antigravity");
MODULE_DESCRIPTION("V-SENSE Virtual Sensor Zero-Copy Driver");
MODULE_VERSION("1.0");

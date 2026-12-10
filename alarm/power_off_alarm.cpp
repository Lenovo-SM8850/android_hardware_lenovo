/*
 * Copyright (C) 2014 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <cutils/android_reboot.h>
#include <cutils/klog.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <string.h>
#include <sys/capability.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#define LOGE(x...) do { KLOG_ERROR("PowerOffAlarm", x); } while (0)
#define LOGI(x...) do { KLOG_INFO("PowerOffAlarm", x); } while (0)

enum alarm_time_type {
    ALARM_TIME,
    RTC_TIME,
};

static int alarm_get_time(enum alarm_time_type time_type,
                          time_t *secs)
{
    if (!secs)
        return -1;

    int fd = open("/dev/rtc0", O_RDONLY);
    if (fd < 0) {
        LOGE("Can't open rtc devfs node\n");
        return -1;
    }

    struct tm tm = {};
    unsigned int cmd = time_type == ALARM_TIME ? RTC_ALM_READ : RTC_RD_TIME;
    int rc = ioctl(fd, cmd, &tm);
    if (rc < 0) {
        LOGE("Unable to get time\n");
    } else {
        time_t local_secs = mktime(&tm);
        *secs = local_secs + tm.tm_gmtoff;
        if (*secs < 0) {
            LOGE("Invalid seconds = %ld\n", *secs);
            rc = -1;
        }
    }

    close(fd);
    return rc;
}

static int alarm_reboot(void)
{
    LOGI("alarm time is up, reboot the phone!\n");
    return android_reboot(ANDROID_RB_RESTART2, 0, "rtc");
}

static int alarm_set_reboot_time_and_wait(time_t secs)
{
    int epollfd = epoll_create(1);
    if (epollfd < 0) {
        LOGE("epoll_create failed\n");
        return -1;
    }

    int fd = timerfd_create(CLOCK_BOOTTIME_ALARM, 0);
    if (fd < 0) {
        LOGE("timerfd_create failed %d \n", fd);
        close(epollfd);
        return -1;
    }

    epoll_event event = {}, events[1] = {};
    struct itimerspec itval = {};
    int nevents;

    event.events = EPOLLIN | EPOLLWAKEUP;
    int rc = epoll_ctl(epollfd, EPOLL_CTL_ADD, fd, &event);
    if (rc < 0) {
        LOGE("epoll_ctl(EPOLL_CTL_ADD) failed \n");
        goto out;
    }

    itval.it_value.tv_sec = secs;
    rc = timerfd_settime(fd, 0, &itval, NULL);
    if (rc < 0) {
        LOGE("timerfd_settime failed %d\n", rc);
        goto out;
    }

    do {
        nevents = epoll_wait(epollfd, events, 1, -1);
    } while (nevents < 0 && errno == EINTR);

    if (nevents < 0) {
        LOGE("Unable to wait on alarm: %s\n", strerror(errno));
        rc = -1;
    } else {
        rc = alarm_reboot();
    }

out:
    close(epollfd);
    close(fd);
    return rc;
}

// The RTC holds a wake time, up to two minutes before the alarm.
static constexpr time_t kMaxWakeLead = 120;

int main()
{
    __user_cap_header_struct header = {_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct caps[_LINUX_CAPABILITY_U32S_3] = {
        {},
        {.effective = CAP_TO_MASK(CAP_WAKE_ALARM),
         .permitted = CAP_TO_MASK(CAP_WAKE_ALARM),
         .inheritable = 0},
    };

    prctl(PR_SET_KEEPCAPS, 1L, 0L, 0L, 0L);
    int rc = capset(&header, caps);
    if (rc < 0) {
        LOGE("capset failed: %s, rc = %d\n", strerror(errno), rc);
        return rc;
    }

    time_t rtc_secs = 0, alarm_secs = 0;

    rc = alarm_get_time(ALARM_TIME, &alarm_secs);
    if (rc < 0 || !alarm_secs)
        goto err;

    rc = alarm_get_time(RTC_TIME, &rtc_secs);
    if (rc < 0 || !rtc_secs)
        goto err;
    LOGI("alarm time in rtc is %ld, rtc time is %ld\n", alarm_secs, rtc_secs);

    if (alarm_secs <= rtc_secs) {
        if (rtc_secs - alarm_secs > kMaxWakeLead) {
            LOGE("alarm is missed\n");
            return -1;
        }
        return alarm_reboot();
    }

    return alarm_set_reboot_time_and_wait(alarm_secs - rtc_secs);

err:
    LOGE("Power off alarm daemon exits!\n");
    return -1;
}

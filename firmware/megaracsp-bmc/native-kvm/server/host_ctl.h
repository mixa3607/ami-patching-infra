#ifndef KVM_HOST_CTL_H
#define KVM_HOST_CTL_H

#include <stdbool.h>
#include <stddef.h>

int host_ctl_init(const char *power_helper);
bool host_ctl_has_power_helper(void);
int host_ctl_run_power(const char *action, char *output, size_t output_size);
int host_ctl_refresh_power_status(bool *power_on);
int host_ctl_read_post_codes(char *output, size_t output_size);

#endif

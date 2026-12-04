// power.h - shutdown/restart/logoff/lock/sleep/hibernate
#ifndef POWER_H
#define POWER_H
int power_shutdown(int delay_sec);
int power_restart(int delay_sec);
int power_logoff(void);
int power_lock(void);
int power_sleep(void);
int power_hibernate(void);
int power_cancel(void); // abort pending shutdown
#endif
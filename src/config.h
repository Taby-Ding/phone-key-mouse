// config.h - macros key config load/save
#ifndef CONFIG_H
#define CONFIG_H
typedef struct { char name[32]; char keys[128]; } MacroKey;
#define MAX_MACROS 16
extern MacroKey g_macros[MAX_MACROS];
extern int g_macro_count;
extern int g_port;
void config_load(void);
void config_save(void);
#endif
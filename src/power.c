// power.c - power operations using ExitWindowsEx / InitiateSystemShutdownExW
#include "power.h"
#include <windows.h>
#include <powrprof.h>
#include <stdio.h>

static BOOL enable_privilege(LPCTSTR name){
    HANDLE tok; BOOL ok=FALSE;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_ADJUST_PRIVILEGES|TOKEN_QUERY,&tok)){
        TOKEN_PRIVILEGES tp; LUID luid;
        if(LookupPrivilegeValue(NULL,name,&luid)){
            tp.PrivilegeCount=1; tp.Privileges[0].Luid=luid; tp.Privileges[0].Attributes=SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(tok,FALSE,&tp,sizeof(tp),NULL,NULL);
            ok=(GetLastError()==ERROR_SUCCESS);
        }
        CloseHandle(tok);
    }
    return ok;
}

int power_shutdown(int delay_sec){
    enable_privilege(SE_SHUTDOWN_NAME);
    // Use InitiateSystemShutdown for a cancelable, delay-aware shutdown
    if(InitiateSystemShutdownExW(NULL,NULL,(DWORD)delay_sec,TRUE,FALSE,SHTDN_REASON_MAJOR_APPLICATION|SHTDN_REASON_MINOR_MAINTENANCE))
        return 0;
    // Fallback: ExitWindowsEx
    return ExitWindowsEx(EWX_SHUTDOWN|EWX_FORCEIFHUNG,0)?0:-1;
}
int power_restart(int delay_sec){
    enable_privilege(SE_SHUTDOWN_NAME);
    if(InitiateSystemShutdownExW(NULL,NULL,(DWORD)delay_sec,TRUE,TRUE,SHTDN_REASON_MAJOR_APPLICATION|SHTDN_REASON_MINOR_MAINTENANCE))
        return 0;
    return ExitWindowsEx(EWX_REBOOT|EWX_FORCEIFHUNG,0)?0:-1;
}
int power_logoff(void){
    return ExitWindowsEx(EWX_LOGOFF,0)?0:-1;
}
int power_lock(void){
    return LockWorkStation()?0:-1;
}
int power_sleep(void){
    // SetSuspendState requires powrprof
    return SetSuspendState(FALSE,FALSE,FALSE)?0:-1;
}
int power_hibernate(void){
    return SetSuspendState(TRUE,FALSE,FALSE)?0:-1;
}
int power_cancel(void){
    enable_privilege(SE_SHUTDOWN_NAME);
    return AbortSystemShutdownW(NULL)?0:-1;
}
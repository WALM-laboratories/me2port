#define _GNU_SOURCE
#include "child.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static void fail(StartupChild *c, const char *s) {
    if (c->error[0]) return;
    snprintf(c->error,sizeof(c->error),"%s",s);
    c->status.phase="ошибка запуска";
    c->status.failure=c->error;
    c->revision++;
    fprintf(stderr,"[startup] %s\n",c->error);
}

void startup_child_open(StartupChild *c, const char *runner, const char *game, const char *images, const char *docs) {
    *c=(StartupChild){.fd=-1,.exit_code=-1,.status={.phase="проверка файлов"}};
    int ends[2];
    if (pipe2(ends,O_CLOEXEC)<0) { fail(c,strerror(errno)); return; }
    char logfile[PATH_MAX];
    int n=snprintf(logfile,sizeof(logfile),"%s/me2-runner.XXXXXX.log",docs);
    int log=n>0 && n<(int)sizeof(logfile) ? mkostemps(logfile,4,O_CLOEXEC) : -1;
    int event_src=-1, log_src=-1;
    if (log<0 || fcntl(ends[0],F_SETFL,O_NONBLOCK)<0 ||
        (event_src=fcntl(ends[1],F_DUPFD_CLOEXEC,4))<0 || (log_src=fcntl(log,F_DUPFD_CLOEXEC,4))<0) {
        fail(c,n<0 || n>=(int)sizeof(logfile) ? "Путь журнала слишком длинный" : strerror(errno));
        goto done;
    }
    posix_spawn_file_actions_t a;
    int err=posix_spawn_file_actions_init(&a);
    if (err) { fail(c,strerror(err)); goto done; }
    if (!(err=posix_spawn_file_actions_adddup2(&a,event_src,3)) &&
        !(err=posix_spawn_file_actions_adddup2(&a,log_src,STDERR_FILENO)) &&
        !(err=posix_spawn_file_actions_addclosefrom_np(&a,4))) {
        char *args[]={(char *)runner,"--game",(char *)game,"--images",(char *)images,
                      "--docs",(char *)docs,"--events-fd","3",NULL};
        pid_t pid;
        err=posix_spawn(&pid,runner,&a,NULL,args,environ);
        if (!err) { c->pid=pid; c->fd=ends[0]; }
    }
    posix_spawn_file_actions_destroy(&a);
    if (err) fail(c,strerror(err));
    else fprintf(stderr,"[startup] runner log: %s\n",logfile);
done:
    close(ends[1]);
    if (c->fd<0) close(ends[0]);
    if (log>=0) close(log);
    if (event_src>=0) close(event_src);
    if (log_src>=0) close(log_src);
}

static bool number(const char **at,unsigned *out,char delimiter) {
    const char *s=*at;
    if (*s<'0' || *s>'9') return false;
    unsigned n=0;
    while (*s>='0' && *s<='9') {
        unsigned digit=(unsigned)(*s++-'0');
        if (n>(UINT_MAX-digit)/10) return false;
        n=n*10+digit;
    }
    if (*s!=delimiter) return false;
    *at=delimiter ? s+1 : s;
    *out=n;
    return true;
}

static void line(StartupChild *c) {
    if (c->error[0]) return;
    const char *s=c->line;
    if (strncmp(s,"M2\t",3)) return;
    s+=3;
    if (!strcmp(s,"ENTRY")) {
        c->entry=true;
        if (!c->error[0] && !c->d3d9) c->status.phase="выполняется код игры";
    } else if (!strcmp(s,"D3D9")) {
        if (!c->entry) return;
        c->d3d9=true;
        c->status.phase="ожидание первого кадра";
    } else if (!strcmp(s,"FIRST_PRESENT")) {
        if (!c->d3d9 || c->first_present) return;
        c->first_present=true;
    } else if (!strncmp(s,"ERROR\t",6) && s[6]) {
        for (const unsigned char *p=(const unsigned char *)s+6;*p;p++) if (*p<32 || *p==127) return;
        fail(c,s+6);
        return;
    } else {
        bool libs=!strncmp(s,"LIBS\t",5);
        if (!libs && strncmp(s,"FILES\t",6)) return;
        s+=libs ? 5 : 6;
        unsigned done,total;
        if (!number(&s,&done,'\t') || !number(&s,&total,0) || (total && done>total)) return;
        if (libs) { c->status.libraries=done; c->status.library_total=total; }
        else { c->status.files=done; c->status.file_total=total; }
        if (!c->error[0] && !c->entry) c->status.phase=libs ? "загрузка библиотек" : "проверка файлов";
    }
    c->revision++;
}

static void drain(StartupChild *c) {
    char data[1024];
    c->input_pending=c->fd>=0;
    for (unsigned turn=0;c->fd>=0 && turn<4;turn++) {
        ssize_t n=read(c->fd,data,sizeof(data));
        if (n<0 && errno==EINTR) continue;
        if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) {
            c->input_pending=!c->reaped && (c->used>0 || c->discard);
            return;
        }
        if (n<=0) { close(c->fd); c->fd=-1; c->input_pending=false; break; }
        for (ssize_t i=0;i<n;i++) {
            unsigned char ch=(unsigned char)data[i];
            if (ch=='\n') {
                if (!c->discard) { c->line[c->used]=0; line(c); }
                c->used=0; c->discard=false;
            } else if (!ch || c->used>=sizeof(c->line)-1) c->discard=true;
            else if (!c->discard) c->line[c->used++]=(char)ch;
        }
    }
}

static void reap(StartupChild *c,int options) {
    if (c->pid<=0) return;
    int status;
    pid_t ret;
    do { ret=waitpid(c->pid,&status,options); } while (ret<0 && errno==EINTR);
    if (ret>0) {
        c->pid=0; c->reaped=true;
        if (WIFEXITED(status)) c->exit_code=WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) c->signal_number=WTERMSIG(status);
    } else if (ret<0 && errno==ECHILD) c->pid=0;
}

void startup_child_poll(StartupChild *c) {
    drain(c);
    reap(c,WNOHANG);
    if (c->reaped && c->fd>=0 && !c->input_pending) { close(c->fd); c->fd=-1; }
    if (c->reaped && !c->input_pending && !c->error[0] && !(c->first_present && !c->exit_code && !c->signal_number)) {
        char reason[128];
        if (c->signal_number) snprintf(reason,sizeof(reason),"Раннер аварийно остановлен: сигнал %d. См. журнал.",c->signal_number);
        else snprintf(reason,sizeof(reason),"Раннер завершился: код %d. См. журнал.",c->exit_code);
        fail(c,reason);
    }
}

void startup_child_close(StartupChild *c) {
    reap(c,WNOHANG);
    if (c->pid>0) {
        kill(c->pid,SIGTERM);
        const struct timespec delay={.tv_nsec=10000000};
        for (unsigned i=0;i<20 && c->pid>0;i++) { nanosleep(&delay,NULL); reap(c,WNOHANG); }
        if (c->pid>0) { kill(c->pid,SIGKILL); reap(c,0); }
    }
    if (c->fd>=0) { close(c->fd); c->fd=-1; }
}

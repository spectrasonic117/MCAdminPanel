#include <ncurses.h>
#include <locale.h>
#include <unistd.h>
#include <signal.h>
#include <spawn.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/sysctl.h>
#include <libproc.h>
#include <mach/mach.h>
#include <time.h>
#include <errno.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include <wchar.h>

extern char **environ;
static pid_t pid;
static int tx=-1, rx=-1, eof;
static volatile sig_atomic_t interrupted;
static char input[512], pending[16384];
static size_t used, count;
static time_t started;
static void interrupt(int sig) { interrupted=1; }

typedef struct {
    FILE *stream;
    char *data, *previous;
    size_t size;
} ScreenRow;
static ScreenRow *rows;
static int row_count, columns, rgb;
static FILE *out;

static void free_rows(void) {
    for(int i=0;i<row_count;i++) {
        if(rows[i].stream) fclose(rows[i].stream);
        free(rows[i].data);
        free(rows[i].previous);
    }
    free(rows);
    rows=NULL; row_count=0;
}

static void begin_frame(void) {
    if(row_count!=LINES || columns!=COLS) {
        free_rows();
        rows=calloc(LINES,sizeof(*rows));
        if(!rows) goto failed;
        row_count=LINES; columns=COLS;
        for(int i=0;i<LINES;i++) {
            rows[i].stream=open_memstream(&rows[i].data,&rows[i].size);
            if(!rows[i].stream) goto failed;
        }
    }
    for(int i=0;i<LINES;i++) rewind(rows[i].stream);
    return;
failed:
    free_rows();
    endwin();
    perror("Pantalla");
    exit(1);
}

static void present(void) {
    int changed=0;
    for(int i=0;i<LINES;i++) {
        ScreenRow *r=&rows[i];
        fputc(0,r->stream);
        fflush(r->stream);
        if(r->previous && !strcmp(r->data,r->previous)) continue;
        if(!changed) fputs("\033[?2026h\0337",stdout);
        changed=1;
        fprintf(stdout,"\033[%d;1H\033[0;%sm\033[2K%s",i+1,rgb?"48;2;19;16;22":"40",r->data);
        if(i==LINES-2) fputs("\033[0m\0337",stdout);
        free(r->previous);
        r->previous=strdup(r->data);
    }
    if(changed) { fputs("\0338\033[?2026l",stdout); fflush(stdout); }
    untouchwin(stdscr);
}

static int capture_mouse;
static void mouse_mode(int enabled) {
    capture_mouse=enabled;
    fputs(enabled?"\033[?1000h\033[?1006h":"\033[?1006l\033[?1000l",stdout);
    fflush(stdout);
}
int mc_open(void) {
    if (!isatty(0) || !isatty(1)) { fprintf(stderr,"Abre MkServer en una terminal.\n"); return 1; }
    setlocale(LC_ALL, "");
    static char frame_buffer[131072];
    setvbuf(stdout,frame_buffer,_IOFBF,sizeof(frame_buffer));
    initscr(); raw(); noecho(); keypad(stdscr, TRUE); timeout(80);
    refresh();
    define_key("\033[<",KEY_MAX+1);
    define_key("\033[A",KEY_UP); define_key("\033[B",KEY_DOWN);
    define_key("\033[H",KEY_HOME); define_key("\033[F",KEY_END);
    mouse_mode(0);
    signal(SIGPIPE,SIG_IGN); signal(SIGINT,interrupt); signal(SIGTERM,interrupt); signal(SIGHUP,interrupt);
    return 0;
}
void mc_close(void) { free_rows(); mouse_mode(0); fputs("\033[0m\033[?25h",stdout); fflush(stdout); endwin(); }
uint64_t mc_input(char *buf,size_t n) { memcpy(buf,input,used); return used; }
int mc_key(int command) {
    int k=getch();
    if (interrupted) { interrupted=0; return 3; }
    if (k==ERR || k==KEY_RESIZE) return 0;
    if (k==KEY_PPAGE) return 7;
    if (k==KEY_NPAGE) return 8;
    if (k==KEY_UP) return 11;
    if (k==KEY_DOWN) return 12;
    if (k==KEY_HOME) return 13;
    if (k==KEY_END) return 14;
    if (k==KEY_MAX+1) {
        // SGR mouse reports: button;column;row followed by M or m.
        int button=0, fields=0;
        for(int i=0;i<32;i++) {
            int c=getch();
            if(c=='M' && fields==2 && capture_mouse) return button==64 ? 15 : button==65 ? 16 : 0;
            if(c==';') fields++;
            else if(c<'0' || c>'9') return 0;
            else if(!fields && button<100) button=button*10+c-'0';
        }
        return 0;
    }
    if (k==3 || (command && !used && k=='Q')) return 3;
    if (k==KEY_F(3)) { mouse_mode(!capture_mouse); return 0; }
    if (k==KEY_F(1) || k==KEY_F(2) || k==KEY_F(4)) return k-KEY_F(0);
    if (k==KEY_F(5) || k==KEY_F(6) || k==27 || k=='\n' || k=='\r' || k==KEY_ENTER) {
        used=0;
        return k==27 ? 9 : k>=KEY_F(5) && k<=KEY_F(6) ? k-KEY_F(0) : 10;
    }
    if (k==KEY_BACKSPACE || k==127 || k==8) {
        if (used) while (--used && (input[used]&0xc0)==0x80) {}
    } else if (k>=32 && k<=255 && used<sizeof(input)-1) input[used++]=k;
    return 0;
}
// ncurses handles keys and resize; ANSI allows exact RGB without changing the terminal palette.
static int wide, width, height;
static const char *colors[]={"38;2;226;222;227","48;2;220;34;60;97;1","38;2;255;156;165",
    "38;2;255;100;118","38;2;255;198;105","38;2;113;222;171","38;2;220;34;60;1",
    "38;2;169;158;170","48;2;47;24;32;97","38;2;142;39;59"};
static const char *basic[]={"37","41;97;1","91","91","93","92","31;1","37","41;97","31"};
static void at(int y,int x,int style) {
    out=rows[y].stream;
    fprintf(out,"\033[%d;%dH\033[0;%s;%sm",y+1,x+1,rgb?"48;2;19;16;22":"40",rgb?colors[style]:basic[style]);
}
// Only SGR can reach the terminal. Cursor movement and other CSI commands are discarded.
static size_t formatting(const char *s,size_t n,int paint) {
    if(n>=2 && s[0]==27 && s[1]=='[') {
        size_t i=2;
        while(i<n && ((s[i]>='0' && s[i]<='9') || s[i]==';')) i++;
        if(i==n || s[i]!='m') return 0;
        if(paint) {
            fwrite(s,1,i+1,out);
            if(i==2 || (i==3 && s[2]=='0') || (i==4 && !memcmp(s+2,"49",2)))
                fputs(rgb?"\033[48;2;19;16;22m":"\033[40m",out);
        }
        return i+1;
    }
    if(n<3 || memcmp(s,"§",2)) return 0;
    int code=tolower((unsigned char)s[2]);
    static const int palette[]={0x000000,0x0000aa,0x00aa00,0x00aaaa,0xaa0000,0xaa00aa,0xffaa00,0xaaaaaa,
                                0x555555,0x5555ff,0x55ff55,0x55ffff,0xff5555,0xff55ff,0xffff55,0xffffff};
    static const int ansi[]={30,34,32,36,31,35,33,37,90,94,92,96,91,95,93,97};
    const char *keys="0123456789abcdef", *key=strchr(keys,code);
    if(code && key) {
        int index=key-keys, color=palette[index];
        if(paint && rgb) fprintf(out,"\033[22;23;24;29;38;2;%d;%d;%dm",color>>16,(color>>8)&255,color&255);
        else if(paint) fprintf(out,"\033[22;23;24;29;%dm",ansi[index]);
    } else {
        int attr=code=='l'?1:code=='o'?3:code=='n'?4:code=='m'?9:code=='r'?0:-1;
        if(attr<0) return 0;
        if(paint && attr) fprintf(out,"\033[%dm",attr);
        if(paint && !attr) fprintf(out,"\033[0;%sm",rgb?"48;2;19;16;22":"40");
    }
    return 3;
}
uint64_t mc_plain(const char *s,size_t n,char *buf,size_t cap) {
    size_t out=0;
    for(size_t i=0;i<n && out<cap;) {
        size_t skip=formatting(s+i,n-i,0);
        if(skip) i+=skip;
        else buf[out++]=s[i++];
    }
    return out;
}
static void draw(int y,int x,int max,int style,const char *s,size_t n,int logline) {
    if(y<0 || y>=LINES || x>=COLS || max<=0) return;
    if(max>COLS-x-1) max=COLS-x-1;
    at(y,x,style);
    while(n && max>0) {
        if(logline) {
            size_t skip=formatting(s,n,1);
            if(skip) { s+=skip; n-=skip; continue; }
        }
        wchar_t c;
        int len=mbtowc(&c,s,n);
        if(len<=0) { s++; n--; continue; }
        int w=wcwidth(c);
        if(w>max) break;
        if(w>=0) { fwrite(s,1,len,out); max-=w; }
        s+=len; n-=len;
    }
}
static void text(int y,int x,int max,int style,const char *s,size_t n) {
    draw(y,x,max,style,s,n,0);
}
static void label(int y,int x,int style,const char *s) { text(y,x,COLS,style,s,strlen(s)); }
static void rule(int y,int x,int len,int style,const char *ch) {
    if(y<0 || y>=LINES || x>=COLS) return;
    at(y,x,style);
    for(int i=0;i<len && x+i<COLS-1;i++) fputs(ch,out);
}
static void meter(int y,const char *title,double value) {
    char tmp[48];
    snprintf(tmp,sizeof(tmp),"%-14s %6.1f%%",title,value);
    label(y,width+3,0,tmp);
    int filled=value>100?22:value<0?0:(int)(value*.22+.5);
    rule(y+1,width+3,filled,6,"━"); rule(y+1,width+3+filled,22-filled,9,"─");
}
void mc_row(uint64_t y,int color,const char *s,size_t n) {
    if(LINES<10 || COLS<40) {
        if(y==0) label(0,0,3,"Amplía la terminal a 40 × 10");
    } else if(y==0) {
        label(0,0,1,"  ◆  Admin Panel Minecraft Server  ");
        if(COLS>=56) label(0,17,7,"by Spectrasonic");
        text(0,COLS-18,17,color,s,n);
    } else if(y==1) {
        label(4,1,6,"▌ CONSOLA"); text(4,13,22,7,s,n);
        rule(4,35,width-36,9,"─");
    } else if(y==2) text(2,2,width-3,0,s,n);
    else if(y==3 && wide) {
        size_t i=0;
        while(i+3<=n && memcmp(s+i,"   ",3)) i++;
        text(14,width+3,25,2,s,i);
        i+=3;
        if(i>=n) label(15,width+3,7,"Nadie conectado");
        for(int row=15;i<n && row<LINES-3;row++) {
            size_t j=i; while(j<n && s[j]!=',') j++;
            label(row,width+3,5,"●"); text(row,width+5,21,0,s+i,j-i); i=j+2;
        }
    } else if(y==3) text(3,2,width-3,2,s,n);
    else if(y==height+4) {
        label(LINES-1,1,2,capture_mouse?"F3: Seleccionar":"F3: Usar rueda");
        if(COLS<126) label(LINES-1,18,2,COLS>=88?"F1 Inicio   F2 Parar   F4 Test   F5 RAM   F6 JVM   Esc Volver   Q Salir":"F1 Inicio F2 Parar Q Salir F5 RAM F6 JVM F4 Test Esc Volver");
        else text(LINES-1,18,COLS-19,2,s,n);
    } else if(y==height+5) {
        rule(LINES-2,0,COLS-1,8," ");
        size_t skip=n>COLS-5?n-COLS+5:0;
        text(LINES-2,2,COLS-4,8,s+skip,n-skip);
    } else {
        label(y+1,1,9,"│"); draw(y+1,3,width-4,color,s,n,1);
    }
    if(y==height+5) present();
}

uint64_t mc_frame(void) {
    static char server[96],machine[64],memory[48],details[64];
    static pid_t sampled_pid;
    static time_t last;
    static uint64_t prev, total, idle;
    time_t now=time(NULL);
    static double syscpu,sysram,java;
    wide=COLS>=106 && LINES>=20;
    width=wide?COLS-30:COLS;
    height=LINES>=10?LINES-8:0;
    const char *ct=getenv("COLORTERM");
    rgb=ct && (strstr(ct,"truecolor") || strstr(ct,"24bit"));
    begin_frame();
    if (now!=last || sampled_pid!=pid) {
        struct proc_taskinfo task={0};
        if (pid) proc_pidinfo(pid,PROC_PIDTASKINFO,0,&task,sizeof(task));
        uint64_t cpu=task.pti_total_user+task.pti_total_system;
        double pct=sampled_pid==pid && cpu>prev && now>last ? (cpu-prev)/1e7/(now-last)/sysconf(_SC_NPROCESSORS_ONLN) : 0;
        sampled_pid=pid;
        prev=cpu; last=now;
        host_cpu_load_info_data_t load={0};
        mach_msg_type_number_t size=HOST_CPU_LOAD_INFO_COUNT;
        mach_port_t host=mach_host_self();
        host_statistics(host,HOST_CPU_LOAD_INFO,(host_info_t)&load,&size);
        uint64_t sum=0, freecpu=load.cpu_ticks[CPU_STATE_IDLE];
        for(int i=0;i<CPU_STATE_MAX;i++) sum+=load.cpu_ticks[i];
        double busy=sum>total ? 100.0*(1.0-(double)(freecpu-idle)/(sum-total)) : syscpu;
        idle=freecpu; total=sum;
        vm_statistics64_data_t vm={0}; size=HOST_VM_INFO64_COUNT;
        host_statistics64(host,HOST_VM_INFO64,(host_info64_t)&vm,&size);
        mach_port_deallocate(mach_task_self(),host);
        uint64_t mem=0; size_t len=sizeof(mem);
        sysctlbyname("hw.memsize",&mem,&len,NULL,0);
        double gb=1073741824.0;
        double taken=(vm.active_count+vm.wire_count+vm.compressor_page_count)*vm_page_size/gb;
        long t=pid ? now-started : 0;
        syscpu=busy; sysram=mem?taken*gb*100/mem:0; java=pct;
        snprintf(memory,sizeof(memory),"RAM (RSS)  %8.0f MB",task.pti_resident_size/1048576.0);
        snprintf(details,sizeof(details),"PID %d  ·  %02ld:%02ld:%02ld",pid,t/3600,t/60%60,t%60);
        if(pid) snprintf(server,sizeof(server),"Minecraft  CPU %.1f%%  RAM %.0f MB",pct,task.pti_resident_size/1048576.0);
        else strcpy(server,"Minecraft  ·  Sin proceso");
        snprintf(machine,sizeof(machine),"Mac  CPU %.0f%%  RAM %.1f/%.1f GB",busy,taken,mem/gb);
    }
    if(LINES>=10 && COLS>=40) {
        rule(1,0,COLS-1,6,"━");
        rule(LINES-3,0,COLS-1,9,"─");
        if(wide) {
            for(int i=2;i<LINES-3;i++) label(i,width,9,"│");
            label(2,width+2,6,"▌ MINECRAFT");
            meter(3,"CPU Java",java);
            label(5,width+3,0,pid?memory:"Sin proceso activo");
            rule(6,width+2,25,9,"─");
            label(7,width+2,6,"▌ MAC · SISTEMA");
            meter(8,"CPU total",syscpu); meter(10,"RAM total",sysram);
            rule(13,width+2,25,9,"─");
            if(pid) label(3,2,7,details);
        } else {
            label(1,1,0,server);
            if(COLS>=76) label(1,39,7,machine);
            if(pid && COLS>=98) label(1,74,7,details);
        }
    }
    return height;
}

int mc_start(uint64_t ram,const char *args,size_t n) {
    if (access("server.jar",R_OK)) return -1;
    char lo[40],hi[40],extra[513],*argv[132]={"java",lo,hi};
    snprintf(lo,sizeof(lo),"-Xms%lluG",(unsigned long long)ram);
    snprintf(hi,sizeof(hi),"-Xmx%lluG",(unsigned long long)ram);
    if(n>=sizeof(extra)) return -2;
    int argc=3,quote=0,word=0;
    char *p=extra;
    // Split quoted flags without invoking a shell or expanding variables.
    for(size_t i=0;i<n;i++) {
        unsigned char c=args[i];
        if (!quote && isspace(c)) { if(word) *p++=0; word=0; continue; }
        if (!word) { if(argc>=128) return -2; argv[argc++]=p; word=1; }
        if (quote && c==quote) quote=0;
        else if (!quote && (c=='\'' || c=='"')) quote=c;
        else if (c=='\\' && quote!='\'') { if(++i==n) return -2; *p++=args[i]; }
        else *p++=c;
    }
    if (quote) return -2;
    *p=0; argv[argc++]="-jar"; argv[argc++]="server.jar"; argv[argc++]="nogui"; argv[argc]=NULL;
    int a[2],b[2];
    if(pipe(a)) return errno;
    if(pipe(b)) { int e=errno; close(a[0]); close(a[1]); return e; }
    posix_spawn_file_actions_t f;
    int err=posix_spawn_file_actions_init(&f);
    if(!err) {
        err=posix_spawn_file_actions_adddup2(&f,a[0],0);
        if(!err) err=posix_spawn_file_actions_adddup2(&f,b[1],1);
        if(!err) err=posix_spawn_file_actions_adddup2(&f,b[1],2);
        if(!err) err=posix_spawn_file_actions_addclose(&f,a[1]);
        if(!err) err=posix_spawn_file_actions_addclose(&f,b[0]);
        if(!err && (fcntl(a[1],F_SETFL,O_NONBLOCK)<0 || fcntl(b[0],F_SETFL,O_NONBLOCK)<0)) err=errno;
        if(!err) err=posix_spawnp(&pid,"java",&f,NULL,argv,environ);
        posix_spawn_file_actions_destroy(&f);
    }
    close(a[0]); close(b[1]);
    if(err) { close(a[1]); close(b[0]); pid=0; return err; }
    tx=a[1]; rx=b[0]; eof=0; count=0; started=time(NULL);
    return 0;
}
int mc_send(const char *s,size_t n) {
    char cmd[512];
    if(n>=sizeof(cmd)) return -1;
    memcpy(cmd,s,n); cmd[n]='\n';
    return write(tx,cmd,n+1)==(ssize_t)n+1 ? 0 : -1;
}
uint64_t mc_line(char *buf,size_t cap) {
    if(rx<0) return 0;
    char *end=memchr(pending,'\n',count);
    if(!end && count<sizeof(pending) && !eof) {
        ssize_t r=read(rx,pending+count,sizeof(pending)-count);
        if(r<0 && (errno==EAGAIN || errno==EINTR)) return 0;
        if(r<=0) eof=1; else count+=r;
        end=memchr(pending,'\n',count);
    }
    if(!end && !eof && count<sizeof(pending)) return 0;
    size_t n=end ? end-pending : count, consumed=n+(end!=NULL), out=0;
    for(size_t i=0;i<n && out<cap;i++) {
        unsigned char c=pending[i];
        if(c==27 && i+1<n && pending[i+1]=='[') {
            size_t len=formatting(pending+i,n-i,0);
            if(len && len<=cap-out) {
                memcpy(buf+out,pending+i,len); out+=len; i+=len-1; continue;
            }
            i+=2; while(i<n && pending[i]<'@') i++;
        } else if(c>=32 && c!=127) buf[out++]=c;
    }
    count-=consumed; memmove(pending,pending+consumed,count);
    if(!out && consumed) buf[out++]=' ';
    return out;
}
int mc_ended(void) {
    if(!eof || count || waitpid(pid,NULL,WNOHANG)!=pid) return 0;
    close(tx); close(rx); tx=rx=-1; pid=0; return 1;
}

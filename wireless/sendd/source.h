/* pull() supplies at most cap bytes; release() returns the current lease.
 * A later share_mem source can copy from one of two producer slots and
 * acknowledge after downstream delivery. No physical addresses in this ABI. */
typedef struct SendSource SendSource;
struct SendSource {
    void *state;
    uint64_t size;
    const char *name;
    bool (*check)(SendSource *);
    ssize_t (*pull)(SendSource *,void *,size_t);
    void (*release)(SendSource *,bool delivered);
    void (*close)(SendSource *);
};
typedef struct { int fd; const char *path; struct stat snap; uint64_t consumed; } Local;
static int snapshot(const char *path,int fd,struct stat *st) {
    return syscall(SYS_newfstatat,path?AT_FDCWD:fd,path?path:"",st,
                   path?AT_SYMLINK_NOFOLLOW:AT_EMPTY_PATH);
}
static bool unchanged(Local *l,const char *path) {
    struct stat s,*o=&l->snap;
    return !snapshot(path,l->fd,&s)&&s.st_dev==o->st_dev&&s.st_ino==o->st_ino&&
        s.st_size==o->st_size&&s.st_mtim.tv_sec==o->st_mtim.tv_sec&&
        s.st_mtim.tv_nsec==o->st_mtim.tv_nsec&&s.st_ctim.tv_sec==o->st_ctim.tv_sec&&
        s.st_ctim.tv_nsec==o->st_ctim.tv_nsec;
}
static bool valid_local(SendSource *s) {
    Local *l=s->state;
    return !l->path||(unchanged(l,NULL)&&unchanged(l,l->path));
}
static ssize_t pull_local(SendSource *s,void *p,size_t n) {
    Local *l=s->state;
    if(!l->path&&!ready(l->fd,POLLIN)) return -1;
    ssize_t got=read(l->fd,p,n);
    if (got>0) l->consumed+=(uint64_t)got;
    return got;
}
static void close_local(SendSource *s) {
    Local *l=s->state; close(l->fd);
}
static bool open_local(SendSource *s,Local *l,const char *file,const char *name,uint64_t size) {
    l->consumed=0;
    l->path=file;
    l->fd=file?open(file,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK):STDIN_FILENO;
    if(l->fd<0||snapshot(NULL,l->fd,&l->snap)) return false;
    if(file) {
        if(!S_ISREG(l->snap.st_mode)||l->snap.st_size<=0) return false;
        size=l->snap.st_size;
        name=strrchr(file,'/'); name=name?name+1:file;
    } else if(!S_ISFIFO(l->snap.st_mode)) return false;
    if(!name||!size||strlen(name)>120||!isalnum((unsigned char)*name)||strstr(name,"..")) return false;
    for(const unsigned char *p=(const unsigned char *)name;*p;p++)
        if(!isalnum(*p)&&!strchr("._-",*p)) return false;
    *s=(SendSource){l,size,name,valid_local,pull_local,NULL,close_local};
    return true;
}

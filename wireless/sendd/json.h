/* Bounded read-only JSON subset. No escaped keys or escaped protocol IDs.
 * Each object member stores a slice of the original buffer. */
#include <ctype.h>
#include <stdbool.h>
#include <string.h>
typedef struct { const char *key,*v; size_t kn,n; int parent; } Member;
typedef struct { Member a[96]; int used; const char *p; } Json;
static void space(Json *j) {
    while(*j->p && strchr(" \n\r\t",*j->p)) j->p++;
}
static bool quoted(Json *j,bool key) {
    if(*j->p!='"') return false;
    j->p++;
    while(*j->p!='"') {
        if((unsigned char)*j->p<32) return false;
        if(*j->p++=='\\') {
            if(key||!*j->p) return false;
            if(*j->p=='u') {
                j->p++;
                for(int i=0;i<4;i++) if(!isxdigit((unsigned char)*j->p++)) return false;
            } else if(!strchr("\"\\/bfnrt",*j->p++)) return false;
        }
    }
    j->p++;
    return true;
}
static bool number_json(Json *j) {
    const char *p=j->p;
    if(*p=='-') p++;
    if(*p=='0') p++;
    else {
        if(!isdigit((unsigned char)*p)) return false;
        while(isdigit((unsigned char)*p)) p++;
    }
    if(*p=='.') {
        p++;
        if(!isdigit((unsigned char)*p)) return false;
        while(isdigit((unsigned char)*p)) p++;
    }
    if(*p=='e'||*p=='E') {
        p++;
        if(*p=='+'||*p=='-') p++;
        if(!isdigit((unsigned char)*p)) return false;
        while(isdigit((unsigned char)*p)) p++;
    }
    j->p=p;
    return true;
}
static bool value(Json *j,int parent,unsigned depth) {
    if(depth>10) return false;
    space(j);
    if(*j->p=='"') return quoted(j,false);
    if(*j->p!='{'&&*j->p!='[') {
        if(!strncmp(j->p,"true",4)||!strncmp(j->p,"null",4)) j->p+=4;
        else if(!strncmp(j->p,"false",5)) j->p+=5;
        else return number_json(j);
        return true;
    }
    char close=*j->p++=='{'?'}':']';
    space(j);
    if(*j->p==close) {j->p++;return true;}
    for(;;) {
        if(j->used>=96) return false;
        int i=j->used++;
        Member *m=j->a+i;
        m->parent=parent;
        if(close=='}') {
            m->key=j->p+1;
            if(!quoted(j,true)) return false;
            m->kn=j->p-1-m->key;
            for(int h=0;h<i;h++) {
                Member *o=j->a+h;
                if(o->parent==parent&&o->kn==m->kn&&!memcmp(o->key,m->key,m->kn)) return false;
            }
            space(j);
            if(*j->p!=':') return false;
            j->p++;space(j);
        }
        m->v=j->p;
        if(!value(j,i,depth+1)) return false;
        m->n=j->p-m->v;
        space(j);
        if(*j->p==close) {j->p++;return true;}
        if(*j->p!=',') return false;
        j->p++;space(j);
    }
}
static bool parse(Json *j,const char *s) {
    *j=(Json){.p=s}; space(j);
    if(*j->p!='{'||!value(j,-1,0)) return false;
    space(j);
    return !*j->p;
}
static int field(Json *j,int parent,const char *name) {
    for(int i=0;i<j->used;i++) {
        Member *m=j->a+i;
        if(m->parent==parent&&m->kn==strlen(name)&&!memcmp(m->key,name,m->kn)) return i;
    }
    return -2;
}
static bool string_field(Json *j,int parent,const char *name,char *out,size_t cap) {
    int i=field(j,parent,name);
    if(i<0) return false;
    Member *m=j->a+i;
    if(*m->v!='"'||m->n<3||m->n-2>=cap) return false;
    for(size_t k=1;k<m->n-1;k++) {
        unsigned char c=m->v[k];
        if(!isalnum(c)&&!strchr("-_.~",c)) return false;
    }
    memcpy(out,m->v+1,m->n-2);out[m->n-2]=0;
    return true;
}

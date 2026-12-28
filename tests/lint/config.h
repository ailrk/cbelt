#ifndef CONFIG_H
#define CONFIG_H
/* what is there depends on WITH_PARENT, and the signatures are there all the time */
typedef struct {
    int start;
    unsigned at;
#ifdef WITH_PARENT
    int parent;
    //@ ConfigToken.up : At token
    int up;
#endif
} ConfigToken;

#ifdef WITH_PARENT
int config_parent(ConfigToken const *t);
#endif
int config_start(ConfigToken const *t);
#endif

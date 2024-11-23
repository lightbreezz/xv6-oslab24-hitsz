#include "kernel/types.h" 
#include "user/user.h"

int main(int argc, char *argv[])
{
    if(argc != 2){
        printf("Sleep needs one argument!\n");
        exit(-1);
    }
    int ticks = atoi(argv[1]);//转换整数
    sleep(ticks);
    printf("nothing happens for a little while\n",ticks);
    exit(0);
}
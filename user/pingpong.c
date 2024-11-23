    #include "kernel/types.h"
    #include "user/user.h"

    int main(int argc, char *argv[])
    {
        int p_ping[2], p_pong[2];
        int buffer = 0;
        if(pipe(p_ping) < 0){
            printf("pipe error\n");
            exit(1);
        }
        if(pipe(p_pong) < 0){
            printf("pipe error\n");
            exit(1);
        }
        int fork_ret = fork();
        if(fork_ret < 0){
            printf("fork error\n");
            exit(1);
        }
        else
        if(fork_ret == 0){
            //child
            //->ping
            //pong->
            close(p_ping[1]); 
            close(p_pong[0]);
            //pre_work finish.
            read(p_ping[0], &buffer, sizeof(int));
            printf("%d: received ping from pid %d\n", getpid(), buffer);//getppid grep the child pid
            buffer = getpid(); //important to deal with the sender_pid
            write(p_pong[1], &buffer, sizeof(int));
            close(p_ping[0]);
            close(p_pong[1]);

        }else{
            //parent
            //->pong
            //ping->
            close(p_ping[0]);
            close(p_pong[1]);
            //pre_work finish.
            buffer = getpid();; //important to deal with the sender_pid
            write(p_ping[1], &buffer, sizeof(int));
            read(p_pong[0], &buffer, sizeof(int));
            printf("%d: received pong from pid %d\n", getpid(),buffer);//fork_ret is the child pid
            close(p_ping[1]);
            close(p_pong[0]);
        }
        exit(0);//the pipe would return to pool by the glibc.
    }

/* XNU 8020 bsd/sys/{sem,shm}_internal.h and bsd/sys/msg.h use packed
 * user64 layouts different from musl's Linux IPC control structures. */
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>

#pragma pack(push,4)
struct xnu_ipc_perm {
    unsigned uid, gid, cuid, cgid;
    unsigned short mode, seq;
    int key;
};
struct xnu_shmid {
    struct xnu_ipc_perm perm;
    size_t size;
    int lpid, cpid;
    unsigned short nattch;
    long atime, dtime, ctime, reserved;
};
struct xnu_semid {
    struct xnu_ipc_perm perm;
    int base;
    unsigned short nsems;
    long otime;
    int pad;
    long ctime;
    int spare[5];
};
struct xnu_msqid {
    struct xnu_ipc_perm perm;
    int first, last;
    unsigned long cbytes, qnum, qbytes;
    int lspid, lrpid;
    long stime;
    int pad1;
    long rtime;
    int pad2;
    long ctime;
    int spare[5];
};
#pragma pack(pop)
_Static_assert(sizeof(struct xnu_shmid)==76 && sizeof(struct xnu_semid)==72, "XNU IPC ABI");
_Static_assert(sizeof(struct sembuf)==6 && SEM_UNDO==010000 && IPC_NOWAIT==04000, "XNU semop ABI");
_Static_assert(sizeof(struct xnu_msqid)==116 && MSG_NOERROR==010000 && MSG_EXCEPT==020000,
               "dreamyOS message queue ABI");

static struct ipc_perm sysv_perm(struct xnu_ipc_perm p)
{
    return (struct ipc_perm){.key=p.key,.seq=p.seq,.uid=p.uid,.gid=p.gid,
        .cuid=p.cuid,.cgid=p.cgid,.mode=p.mode&0777};
}

static long sysv_msg(long n, int id, long b, long c, long d, long e)
{
    /* Both ABIs store the message type in one signed x86_64 long. Only
     * msgctl needs a converted buffer. Pass the payload directly to XNU. */
    if (n==SYS_msgget) return BSD(259,id,b,0,0,0,0);
    if (n==SYS_msgsnd) {
        if (d & ~IPC_NOWAIT) return -ENOTSUP;
        return BSD(260,id,b,c,d,0,0);
    }
    if (n==SYS_msgrcv) {
        if (e & ~(IPC_NOWAIT|MSG_NOERROR|MSG_EXCEPT)) return -ENOTSUP;
        return BSD(261,id,b,c,d,e,0);
    }
    int cmd=b;
    struct msqid_ds *buf=(void *)c;
    if (cmd==IPC_RMID) return BSD(258,id,0,0,0,0,0);
    if (cmd!=IPC_STAT && cmd!=IPC_SET) return -ENOTSUP;
    if (!buf) return -EFAULT;
    struct xnu_msqid st={0};
    if (cmd==IPC_SET) {
        st.perm.uid=buf->msg_perm.uid;
        st.perm.gid=buf->msg_perm.gid;
        st.perm.mode=buf->msg_perm.mode&0777;
        st.qbytes=buf->msg_qbytes;
    }
    long r=BSD(258,id,cmd,&st,0,0,0);
    if (!r && cmd==IPC_STAT) {
        *buf=(struct msqid_ds){.msg_perm=sysv_perm(st.perm),.msg_cbytes=st.cbytes,
            .msg_qnum=st.qnum,.msg_qbytes=st.qbytes,.msg_lspid=st.lspid,.msg_lrpid=st.lrpid,
            .msg_stime=st.stime,.msg_rtime=st.rtime,.msg_ctime=st.ctime};
    }
    return r;
}

static long sysv_shmctl(int id, int cmd, struct shmid_ds *buf)
{
    if (cmd==IPC_RMID) return BSD(263,id,0,0,0,0,0);
    if (cmd!=IPC_STAT && cmd!=IPC_SET) return -ENOTSUP;
    if (!buf) return -EFAULT;
    struct xnu_shmid st={0};
    if (cmd==IPC_SET) {
        st.perm.uid=buf->shm_perm.uid;
        st.perm.gid=buf->shm_perm.gid;
        st.perm.mode=buf->shm_perm.mode&0777;
    }
    long r=BSD(263,id,cmd,&st,0,0,0);
    if (!r && cmd==IPC_STAT) {
        *buf=(struct shmid_ds){.shm_perm=sysv_perm(st.perm),.shm_segsz=st.size,
            .shm_lpid=st.lpid,.shm_cpid=st.cpid,.shm_nattch=st.nattch,
            .shm_atime=st.atime,.shm_dtime=st.dtime,.shm_ctime=st.ctime};
        if (st.perm.mode&0x400) buf->shm_perm.mode|=SHM_DEST;
    }
    return r;
}

static long sysv_semctl(int id, int num, int cmd, long arg)
{
    static const unsigned char commands[]={
        [GETNCNT]=3,[GETPID]=4,[GETVAL]=5,[GETALL]=6,[GETZCNT]=7,[SETVAL]=8,[SETALL]=9
    };
    if (cmd==IPC_RMID) return BSD(254,id,num,0,0,0,0);
    if (cmd!=IPC_STAT && cmd!=IPC_SET) {
        if ((unsigned)cmd>=sizeof commands || !commands[cmd]) return -ENOTSUP;
        return BSD(254,id,num,commands[cmd],arg,0,0);
    }
    struct semid_ds *buf=(void *)arg;
    if (!buf) return -EFAULT;
    struct xnu_semid st={0};
    if (cmd==IPC_SET) {
        st.perm.uid=buf->sem_perm.uid;
        st.perm.gid=buf->sem_perm.gid;
        st.perm.mode=buf->sem_perm.mode&0777;
    }
    long r=BSD(254,id,num,cmd,&st,0,0);
    if (!r && cmd==IPC_STAT) {
        *buf=(struct semid_ds){.sem_perm=sysv_perm(st.perm),.sem_nsems=st.nsems,
            .sem_otime=st.otime,.sem_ctime=st.ctime};
    }
    return r;
}

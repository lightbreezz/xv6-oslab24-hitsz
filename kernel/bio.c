// Buffer cache.
//
// The buffer cache is a linked list of buf structures holding
// cached copies of disk block contents.  Caching disk blocks
// in memory reduces the number of disk reads and also provides
// a synchronization point for disk blocks used by multiple processes.
//
// Interface:
// * To get a buffer for a particular disk block, call bread.
// * After changing buffer data, call bwrite to write it to disk.
// * When done with the buffer, call brelse.
// * Do not use the buffer after calling brelse.
// * Only one process at a time can use a buffer,
//     so do not keep them longer than necessary.


#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "riscv.h"
#include "defs.h"
#include "fs.h"
#include "buf.h"
//结构体指针与结构体的获取成员总是混
//感谢Clouder，教我学会“偷”hh
#define NBUCKETS 13
//双向链表 or 双端队列
void push_front(struct buf *head, struct buf *node);
void push_back(struct buf *head, struct buf *node);
struct buf* pop(struct buf *head);
struct {
  struct spinlock locks[NBUCKETS];
  struct buf buf[NBUF];

  // Linked list of all buffers, through prev/next.
  // Sorted by how recently the buffer was used.
  // head.next is most recent, head.prev is least.
 struct buf hashbucket[NBUCKETS]; //每个哈希队列一个linked list及一个lock
 int freenum[NBUCKETS];//vital to steal
} bcache;

void
binit(void)
{
  struct buf *b;

  //initlock(&bcache.lock, "bcache");
  //初始化
   for(int i = 0; i < NBUCKETS; ++i){
    initlock(&bcache.locks[i], "bcache");
    bcache.freenum[i] = 0;
   }
  // Create linked list of buffers
  // bcache.head.prev = &bcache.head;
  // bcache.head.next = &bcache.head;
  //头节点尾节点都是本身（初始化）
  for(int i = 0; i < NBUCKETS; ++i){
    bcache.hashbucket[i].prev = &bcache.hashbucket[i];
    bcache.hashbucket[i].next = &bcache.hashbucket[i];
  }
  //一个环形链表
  // for(b = bcache.buf; b < bcache.buf+NBUF; b++){
  //   b->next = bcache.head.next;
  //   b->prev = &bcache.head;
  //   initsleeplock(&b->lock, "buffer");
  //   bcache.head.next->prev = b;
  //   bcache.head.next = b;
  // }
  //每个NBUF一个环形链表
  for(int i = 0; i < NBUF; ++i){
    b = &bcache.buf[i];
    // b->next = bcache.hashbucket.next;
    // b->prev = &bcache.hashbucket;
    initsleeplock(&b->lock, "buffer");
    // bcache.hashbucket.next->prev = b;
    // bcache.hashbucket.next = b;
    //按照hash值来分配
    push_front(&bcache.hashbucket[i % NBUCKETS], b);
    ++bcache.freenum[i % NBUCKETS];
  }
  //printf("bcache init finished\n");
}

// Look through buffer cache for block on device dev.
// If not found, allocate a buffer.
// In either case, return locked buffer.
static struct buf*
bget(uint dev, uint blockno)
{
  struct buf *b;
  int hash_now = blockno % NBUCKETS; //块号
  acquire(&bcache.locks[hash_now]);
  //printf("bget dev %d blockno %d, p %d, free %d\n", dev,blockno, hash_now, bcache.freenum[hash_now]);
  // Is the block already cached?
  for(b = bcache.hashbucket[hash_now].next; b != &bcache.hashbucket[hash_now]; b = b->next){
    if(b->dev == dev && b->blockno == blockno){
      if(b->refcnt == 0) 
        bcache.freenum[hash_now]--;
      b->refcnt++; //match!
      release(&bcache.locks[hash_now]);
      acquiresleep(&b->lock); //获取找到的缓冲区的睡眠锁 b->lock，确保在对该缓冲区进行操作时不会被其他线程干扰。
      return b;
    }
  }

  // Not cached.
  // Recycle the least recently used (LRU) unused buffer.
  // for(b = bcache.head.prev; b != &bcache.head; b = b->prev){
  //   if(b->refcnt == 0) {
  //     b->dev = dev;
  //     b->blockno = blockno;
  //     b->valid = 0;
  //     b->refcnt = 1;
  //     release(&bcache.lock);
  //     acquiresleep(&b->lock);
  //     return b;
  //   }
  // }
  //I use hash instead of LRU, for nevertheless we should lock the links while searching
  if(bcache.freenum[hash_now] == 0){
    int max_free = 0, max_id = 0;//like kalloc
    for(int i = 0; i < NBUCKETS; ++i){
      if(bcache.freenum[i] > max_free){
        max_free = bcache.freenum[i];
        max_id = i;
      }
    }
    if(max_free == 0)
      panic("no free buffer");
    acquire(&bcache.locks[max_id]);
    int steal_num = bcache.freenum[max_id] / 2;
    bcache.freenum[max_id] -= steal_num, bcache.freenum[hash_now] += steal_num;
    for(int i = 0; i < steal_num; ++i){
      b = pop(&bcache.hashbucket[max_id]);
      push_back(&bcache.hashbucket[hash_now], b);
      //不是在这里定义
      // b->dev = dev;
      // b->blockno = blockno;
      // b->valid = 0;
      // b->refcnt = 1;
    }
    release(&bcache.locks[max_id]);
  }
  //从后往前更新,想象成竖的链表的底部
  for(b = bcache.hashbucket[hash_now].prev; b != &bcache.hashbucket[hash_now]; b = b->prev){
    if(b->refcnt == 0){  // free
      bcache.freenum[hash_now]--;
      //一不小心写成回收了hh
      //push_back(&bcache.hashbucket[hash_now], b);
      b->dev = dev;
      b->blockno = blockno;
      b->valid = 0;
      b->refcnt = 1;
      //可用了，分配完了才释放
      release(&bcache.locks[hash_now]);
      acquiresleep(&b->lock);
      return b;
    }
  }
  //如果前面没能分配，到这里就 panic
  panic("bget: no buffers");
}

// Return a locked buf with the contents of the indicated block.
struct buf*
bread(uint dev, uint blockno)
{
  struct buf *b;

  b = bget(dev, blockno);
  if(!b->valid) {
    virtio_disk_rw(b, 0);
    b->valid = 1;
  }
  return b;
}

// Write b's contents to disk.  Must be locked.
void
bwrite(struct buf *b)
{
  if(!holdingsleep(&b->lock))
    panic("bwrite");
  virtio_disk_rw(b, 1);
}

// Release a locked buffer.
// Move to the head of the most-recently-used list.
void
brelse(struct buf *b)
{
  //睡眠🔒，便于对缓冲区进行操作
  if(!holdingsleep(&b->lock))
    panic("brelse");

  releasesleep(&b->lock);
  int hash_now = b->blockno % NBUCKETS;
  acquire(&bcache.locks[hash_now]);
  b->refcnt--;
  if (b->refcnt == 0) {
    // no one is waiting for it.
    //不用修改，记得加上num
    b->next->prev = b->prev;
    b->prev->next = b->next;
    b->next = bcache.hashbucket[hash_now].next;
    b->prev = &bcache.hashbucket[hash_now];
    bcache.hashbucket[hash_now].next->prev = b;
    bcache.hashbucket[hash_now].next = b;
    bcache.freenum[hash_now]++;
  }
  
  release(&bcache.locks[hash_now]);
}

void
bpin(struct buf *b) {
  //无脑修改
  int hash_now = b->blockno % NBUCKETS;
  acquire(&bcache.locks[hash_now]);
  b->refcnt++;
  release(&bcache.locks[hash_now]);
}

void
bunpin(struct buf *b) {
  int hash_now = b->blockno % NBUCKETS;
  acquire(&bcache.locks[hash_now]);
  b->refcnt--;
  release(&bcache.locks[hash_now]);
}


//head 不表示数据，只是一个链表头
//类似一个环形链表，把 head->prev 作为尾节点，head->next 表示头节点
void push_front(struct buf *head, struct buf *node) {
  //update neighbor
  node->prev = head, node->next = head->next;
  //update head
  head->next->prev = node; //头节点的下一个节点的前驱指针指向新节点
  head->next = node; //头节点的后继指针指向新节点
}

void push_back(struct buf *head, struct buf *node) {
  //update neighbor
  node->prev = head->prev, node->next = head;
  //update head
  head->prev->next = node; //尾节点的上一个节点的后继指针指向新节点
  head->prev = node; //尾节点的前驱指针指向新节点
}

//出队列，从后往前，找到第一个 refcnt=0，然后删除之
struct buf* pop(struct buf *head) {
  struct buf* b;
  for(b = head->prev; b != head;b = b->prev) {
    if(b->refcnt == 0) {
      b->prev->next = b->next;
      b->next->prev = b->prev;
      return b;
    }
  }
  return 0;
}
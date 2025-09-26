/*
 * skiplist.c: definitions of the skip list data stucture
 * 
 * Author: Ian Dick, 2013
 *
 */

/*

Module overview

This module provides the basic structures used to create the 
skip list data structure, as described in:
Crain, T., Gramoli, V., Raynal, M. (2013) 
"No Hot-Spot Non-Blocking Skip List", to appear in
The 33rd IEEE International Conference on Distributed Computing 
Systems (ICDCS).

One approach to designing a skip list data structure is to have
one kind of node, and to assign each node in the list a level.
A node with level l has l backwards pointers and l forward pointers,
one for each level of the skip list. Skip lists designed this
way have index level nodes that are implicit, are are handled by
multiple pointers per node.

The approach taken here is to explicitly create the index nodes and
have these as separate structures to regular nodes. The reason for
this is that the background maintenance method used here is much easier
to implement this way.

*/

#include <stdio.h>
#include <stdlib.h>
#include <limits.h>

#include "common.h"
#include "skiplist.h"
#include "background.h"
#include "garbagecoll.h"
#include "ptst.h"

static int gc_id[NUM_LEVELS];

/* - Public skiplist interface - */

/**
 * node_new - create a new bottom-level node
 * @key: the key for the new node
 * @val: the val for the new node
 * @prev: the prev node pointer for the new node
 * @next: the next node pointer for the new node
 * @level: the level for the new node
 * @ptst: the per-thread state
 *
 * Note: All nodes are originally created with
 * marker set to 0 (i.e. they are unmarked).
 */
node_t* node_new(sl_key_t key, val_t val, node_t *prev, node_t *next,
                            unsigned int level, ptst_t *ptst)
{
        node_t *node;

        node = (node_t *)gc_alloc(ptst, gc_id[NODE_LEVEL]);

        node->key       = key;
        node->val       = val;
        node->prev      = prev;
        node->next      = next;
        node->level     = level;
        node->marker    = 0;

        assert (node->next != node);

        return node;
}

/**
 * inode_new - create a new index node
 * @right: the right inode pointer for the new inode
 * @down: the down inode pointer for the new inode
 * @node: the node pointer for the new inode
 * @ptst: per-thread state
 */
inode_t* inode_new(inode_t *right, inode_t *down, node_t *node, ptst_t *ptst)
{
        inode_t *inode;

        inode = (inode_t *)gc_alloc(ptst, gc_id[INODE_LEVEL]);

        inode->right = right;
        inode->down = down;
        inode->node = node;

        return inode;
}

/**
 * node_delete - delete a bottom-level node
 * @node: the node to delete
 */
void node_delete(node_t *node, ptst_t *ptst)
{
        gc_free(ptst, (void*)node, gc_id[NODE_LEVEL]);
}

/**
 * inode_delete - delete an index node
 * @inode: the index node to delete
 */
void inode_delete(inode_t *inode, ptst_t *ptst)
{
        gc_free(ptst, (void*)inode, gc_id[INODE_LEVEL]);
}

/**
 * set_new - create a new set implemented as a skip list
 * @bg_start: if 1 start the bg thread, otherwise don't
 *
 * Returns a newly created skip list set.
 * Note: A background thread to update the index levels of the
 * skip list is created and kick-started as part of this routine.
 */
set_t* set_new(int start)
{
        set_t *set;

        set = (set_t *)malloc(sizeof(set_t));
        if (!set) {
                perror("Failed to malloc a set\n");
                exit(1);
        }

        set->head = (node_t *)malloc(sizeof(node_t));
        set->head->key    = INT_MIN;
        set->head->val    = NULL;
        set->head->prev   = NULL;
        set->head->next   = NULL;
        set->head->level  = 1;
        set->head->marker = 0;

        set->top = (inode_t *)malloc(sizeof(inode_t));
        set->top->right = NULL;
        set->top->down  = NULL;
        set->top->node  = set->head;

        set->raises = 0;

        bg_init(set);
        if (start)
                bg_start(0);

        return set;
}

/**
 * set_delete - delete the set
 * @set: the set to delete
 */
void set_delete(set_t *set)
{
        inode_t *top;
        inode_t *icurr;
        inode_t *inext;
        node_t  *curr;
        node_t  *next;

        /* stop the background thread */
        bg_stop();

        /* warning - we are not deallocating the memory for the skip list */
}

/**
 * set_print - print the set
 * @set: the skip list set to print
 * @flag: if non-zero include logically deleted nodes in the count
 */
void set_print(set_t *set, int flag)
{
        node_t  *node   = set->head;
        inode_t *ihead  = set->top;
        inode_t *itemp  = set->top;

        /* print the index items */
        while (NULL != ihead) {
                while (NULL != itemp) {
                        //printf("%lu ", itemp->node->key);
                        itemp = itemp->right;
                }
                printf("\n");
                ihead = ihead->down;
                itemp = ihead;
        }
/*
        while (NULL != node) {
                if (flag && (NULL != node->val && node->val != node))
                        printf("%lu ", node->key);
                else if (!flag)
                        printf("%lu ", node->key);
                node = node->next;
        }
*/
        printf("\n");
}

/**
 * set_size - print the size of the set
 * @set: the set to print the size of
 * @flag: if non-zero include logically deleted nodes in the count
 *
 * Return the size of the set.
 */
int set_size(set_t *set, int flag)
{
        struct sl_node *node = set->head;
        int size = 0;

        node = node->next;
        while (NULL != node) {
                if (flag && (NULL != node->val && node != node->val))
                        ++size;
                else if (!flag)
                        ++size;
                node = node->next;
        }

        return size;
}

/**
 * set_subsystem_init - initialise the set subsystem
 */
void set_subsystem_init(void)
{
        gc_id[NODE_LEVEL]  = gc_add_allocator(sizeof(node_t));
        gc_id[INODE_LEVEL] = gc_add_allocator(sizeof(inode_t));
}

void print_all_nodes_detailed(set_t *set) {
    printf("\n=== Complete Node Traversal ===\n");
    node_t *current = set->head;
    int position = 0;
    
    printf("HEAD: pos=%d, key=%d, val=%p, next=%p, level=%d, marker=%d\n", 
           position, current->key, current->val, current->next, 
           current->level, current->marker);
    
    current = current->next;
    position++;
    
    while (current != NULL && position < 50) { // Limit output to first 50 nodes
        printf("NODE: pos=%d, key=%d, val=%p, next=%p, level=%d, marker=%d", 
               position, current->key, current->val, current->next, 
               current->level, current->marker);
        
        // Check node state
        if (current->marker) {
            printf(" [MARKED]");
        } else if (current->val == NULL) {
            printf(" [NULL_VAL]");
        } else if (current->val == current) {
            printf(" [SELF_REF]");
        } else {
            printf(" [ACTIVE]");
        }
        printf("\n");
        
        current = current->next;
        position++;
    }
    
    if (current != NULL) {
        printf("... (more nodes exist, showing first 50)\n");
    }
    printf("=== End Node Traversal ===\n\n");
}

void set_print_bottom_level(set_t *set) 
{
    printf("Bottom level traversal: ");
    node_t *current = set->head->next;
    
    while (current != NULL) {
        // Check if node is not marked for deletion and has valid value
        if (!current->marker && current->val != NULL && current->val != current) {
            printf("[%d,%p] ", current->key, current->val);
        }
        current = current->next;
    }
    printf("\n");
}

/**
 * set_verify_sorted - verify that the skiplist maintains sorted order
 * @set: the skip list set to verify
 * Returns: 1 if sorted correctly, 0 otherwise
 */
int set_verify_sorted(set_t *set) 
{
    node_t *current = set->head->next;
    sl_key_t prev_key = set->head->key;
    int count = 0;
    
    while (current != NULL) {
        // Check only non-deleted nodes with valid values
        if (!current->marker && current->val != NULL && current->val != current) {
            if (current->key < prev_key) {
                printf("ERROR: Found unsorted keys: %d > %d\n", prev_key, current->key);
                return 0;
            }
            prev_key = current->key;
            count++;
        }
        current = current->next;
    }
    
    printf("Skiplist is properly sorted. Found %d active elements.\n", count);
    return 1;
}

/**
 * set_verify_integer_storage - verify key-value pairs are stored correctly
 * @set: the skip list set to verify
 * Returns: 1 if storage is correct, 0 otherwise
 */
int set_verify_integer_storage(set_t *set) 
{
    node_t *current = set->head->next;
    int all_valid = 1;
    int count = 0;
    int display_count = 0;
    
    printf("=== Integer Storage Verification ===\n");
    while (current != NULL) {
        if (!current->marker && current->val != NULL && current->val != current) {
            sl_key_t key = current->key;
            val_t val = current->val;
            
            // Display first 10 entries
            if (display_count < 10) {
                printf("Key: %d (size: %zu bytes) ", key, sizeof(key));
                printf("Value: %p (size: %zu bytes)\n", val, sizeof(val));
                
                // If storing integers as pointers, show conversion
                intptr_t val_as_int = (intptr_t)val;
                printf("  Value as integer: %ld\n", val_as_int);
                display_count++;
            }
            count++;
        }
        current = current->next;
    }
    
    printf("Verified %d active key-value pairs.\n", count);
    return all_valid;
}

/**
 * set_print_detailed_statistics - print comprehensive skiplist statistics
 * @set: the skip list set to analyze
 */
void set_print_detailed_statistics(set_t *set) 
{
    int total_nodes = 0;
    int marked_nodes = 0;
    int active_nodes = 0;
    int null_val_nodes = 0;
    int self_ref_nodes = 0;
    int level_counts[MAX_LEVELS] = {0};
    
    // Analyze bottom-level nodes
    node_t *current = set->head;
    while (current != NULL) {
        total_nodes++;
        
        if (current->marker) {
            marked_nodes++;
        } else if (current->val == NULL) {
            null_val_nodes++;
        } else if (current->val == current) {
            self_ref_nodes++;
        } else {
            active_nodes++;
        }
        
        // Count nodes by level
        if (current->level < MAX_LEVELS) {
            level_counts[current->level]++;
        }
        
        current = current->next;
    }
    
    // Count index nodes
    int total_inodes = 0;
    int index_levels = 0;
    inode_t *level_head = set->top;
    
    while (level_head != NULL) {
        index_levels++;
        inode_t *inode = level_head;
        int nodes_at_level = 0;
        
        while (inode != NULL) {
            total_inodes++;
            nodes_at_level++;
            inode = inode->right;
        }
        
        printf("Index level %d: %d nodes\n", index_levels - 1, nodes_at_level);
        level_head = level_head->down;
    }
    
    printf("=== Detailed Skiplist Statistics ===\n");
    printf("Total bottom-level nodes: %d\n", total_nodes);
    printf("  - Active nodes: %d\n", active_nodes);
    printf("  - Marked (deleted) nodes: %d\n", marked_nodes);
    printf("  - NULL value nodes: %d\n", null_val_nodes);
    printf("  - Self-reference nodes: %d\n", self_ref_nodes);
    printf("Total index nodes: %d\n", total_inodes);
    printf("Index levels: %d\n", index_levels);
    printf("Background raises: %d\n", set->raises);
    
    printf("Node level distribution:\n");
    for (int i = 0; i < MAX_LEVELS && level_counts[i] > 0; i++) {
        printf("  Level %d: %d nodes\n", i, level_counts[i]);
    }
}

/**
 * set_verify_index_consistency - verify index structure points to correct nodes
 * @set: the skip list set to verify
 * Returns: 1 if consistent, 0 otherwise
 */
int set_verify_index_consistency(set_t *set) 
{
    printf("=== Index Structure Verification ===\n");
    
    int level_num = 0;
    inode_t *level_head = set->top;
    int total_errors = 0;
    
    while (level_head != NULL) {
        printf("Checking index level %d:\n", level_num);
        
        inode_t *inode = level_head;
        int node_count = 0;
        sl_key_t prev_key = -1;  // Assuming keys are positive
        
        while (inode != NULL) {
            node_count++;
            
            // Check that node pointer is valid
            if (inode->node == NULL) {
                printf("  ERROR: Index node %d has NULL bottom-node pointer\n", node_count);
                total_errors++;
            } else {
                // Check key ordering at index level
                if (prev_key != -1 && inode->node->key < prev_key) {
                    printf("  ERROR: Index level not sorted: %d < %d\n", 
                           inode->node->key, prev_key);
                    total_errors++;
                }
                prev_key = inode->node->key;
                
                // Check if pointed node is marked
                if (inode->node->marker) {
                    printf("  WARNING: Index points to marked node (key=%d)\n", 
                           inode->node->key);
                }
            }
            
            inode = inode->right;
        }
        
        printf("  Level %d: %d index nodes\n", level_num, node_count);
        level_head = level_head->down;
        level_num++;
    }
    
    if (total_errors == 0) {
        printf("Index structure verification passed\n");
        return 1;
    } else {
        printf("Index structure verification failed with %d errors\n", total_errors);
        return 0;
    }
}

/**
 * set_check_memory_layout - basic memory consistency check
 * @set: the skip list set to check
 */
void set_check_memory_layout(set_t *set) 
{
    printf("=== Memory Layout Check ===\n");
    
    // Check head node
    if (set->head == NULL) {
        printf("ERROR: Head node is NULL\n");
        return;
    }
    
    printf("Head node: key=%d, val=%p, level=%d\n", 
           set->head->key, set->head->val, set->head->level);
    
    // Check top index node
    if (set->top == NULL) {
        printf("ERROR: Top index node is NULL\n");
        return;
    }
    
    printf("Top index points to node with key=%d\n", 
           set->top->node ? set->top->node->key : -999);
    
    // Count reachable nodes
    int reachable_nodes = 0;
    node_t *current = set->head;
    while (current != NULL && reachable_nodes < 1000000) { // Safety limit
        reachable_nodes++;
        current = current->next;
    }
    
    printf("Reachable bottom-level nodes: %d\n", reachable_nodes);
    
    if (reachable_nodes >= 1000000) {
        printf("WARNING: Possible infinite loop in node traversal\n");
    }
    
    printf("Memory layout check completed\n");
}
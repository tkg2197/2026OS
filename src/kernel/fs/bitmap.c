#include "mod.h"

static uint32 bitmap_search_and_set(uint32 block, uint32 count)
{
    buffer_t *buf = buffer_get(block);
    if (!buf)
        return (uint32)-1;
    for (uint32 bit = 0; bit < count; bit++) {
        uint8 *byte = &buf->data[bit / BIT_PER_BYTE];
        if (*byte == 0xff) {
            bit += BIT_PER_BYTE - 1;
            continue;
        }
        uint8 mask = 1u << (bit % BIT_PER_BYTE);
        if (!(*byte & mask)) {
            *byte |= mask;
            buffer_write(buf);
            buffer_put(buf);
            return bit;
        }
    }
    buffer_put(buf);
    return (uint32)-1;
}

static void bitmap_clear(uint32 first, uint32 index)
{
    buffer_t *buf = buffer_get(first + index / BIT_PER_BLOCK);
    if (!buf)
        return;
    index %= BIT_PER_BLOCK;
    buf->data[index / BIT_PER_BYTE] &= ~(1u << (index % BIT_PER_BYTE));
    buffer_write(buf);
    buffer_put(buf);
}

static uint32 bitmap_alloc(uint32 first, uint32 count, uint32 base)
{
    for (uint32 i = 0; i < count; i += BIT_PER_BLOCK) {
        uint32 bit = bitmap_search_and_set(first + i / BIT_PER_BLOCK,
                                           MIN(count - i, BIT_PER_BLOCK));
        if (bit != (uint32)-1)
            return base + i + bit;
    }
    return (uint32)-1;
}

uint32 bitmap_alloc_block(void)
{
    return bitmap_alloc(sb.data_bitmap_firstblock, sb.data_blocks, sb.data_firstblock);
}

uint32 bitmap_alloc_inode(void)
{
    return bitmap_alloc(sb.inode_bitmap_firstblock, sb.total_inodes, 0);
}

void bitmap_free_block(uint32 block)
{
    if (block - sb.data_firstblock < sb.data_blocks)
        bitmap_clear(sb.data_bitmap_firstblock, block - sb.data_firstblock);
}

void bitmap_free_inode(uint32 ino)
{
    if (ino < sb.total_inodes)
        bitmap_clear(sb.inode_bitmap_firstblock, ino);
}

/* 打印某个bitmap中所有分配出去的bit */
void bitmap_print(bool print_data_bitmap)
{
    uint32 first_block, bitmap_blocks, total_bits;
    uint32 global_base, current_bit = 0;

    if (print_data_bitmap) {
		printf("data bitmap alloced bits:\n");
        first_block = sb.data_bitmap_firstblock;
        bitmap_blocks = sb.data_bitmap_blocks;
        total_bits = sb.data_blocks;
        global_base = sb.data_firstblock;
    } else {
		printf("inode bitmap alloced bits:\n");
		first_block = sb.inode_bitmap_firstblock;
        bitmap_blocks = sb.inode_bitmap_blocks;
        total_bits = sb.total_inodes;
        global_base = 0;
    }

    for (uint32 block = 0; block < bitmap_blocks; block++)
	{
        uint32 bitmap_block_num = first_block + block;
        uint32 bits_in_this_block = BIT_PER_BLOCK;

        // 最后一个 block 可能不满
        if (current_bit + BIT_PER_BLOCK > total_bits)
            bits_in_this_block = total_bits - current_bit;

        buffer_t *buf = buffer_get(bitmap_block_num);

        if (!buf)
            return;
        // 遍历该 block 中的有效 bit
        for (uint32 byte = 0; byte < (bits_in_this_block + BIT_PER_BYTE - 1) / BIT_PER_BYTE; byte++)
		{
            for (uint32 shift = 0; shift < BIT_PER_BYTE; shift++)
			{
                if (current_bit >= total_bits)
					break;

                uint8 mask = (uint8)(1U << shift);
                if (buf->data[byte] & mask)
                    printf("%d ", global_base + current_bit);
                current_bit++;
            }
        }
        buffer_put(buf);
    }
	printf("over!\n\n");
}

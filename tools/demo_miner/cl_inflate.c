/*
Copyright (C) 2026 The kp-engine contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.
*/
/*
 * cl_inflate.c: streaming raw DEFLATE decoder (see cl_inflate.h).
 *
 * Codes are decoded one bit at a time against the canonical code counts (fast enough for downloads and network packets: tens of MB/s).
 * Each step works on a copy of the input position and bit buffer and is committed only when it completes, so running out of input in the
 * middle of a step leaves the decoder where the step started.
 */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "cl_inflate.h"

enum { M_HEADER, M_STORED, M_CODES, M_DONE };

#define NEEDMORE	(-100)		// internal: the step needs bytes that were not given

typedef struct
{
	const unsigned char	*in;
	int			inlen, pos;
	unsigned	bitbuf;
	int			bitcnt;
} br_t;

static int Need (br_t *b, int n)
{
	while (b->bitcnt < n)
	{
		if (b->pos >= b->inlen)
			return 0;
		b->bitbuf |= (unsigned)b->in[b->pos++] << b->bitcnt;
		b->bitcnt += 8;
	}
	return 1;
}

/* n bits (n <= 16), first bit lowest; NEEDMORE when the input ends */
static int Bits (br_t *b, int n)
{
	int		v;

	if (!n)
		return 0;
	if (!Need (b, n))
		return NEEDMORE;
	v = (int)(b->bitbuf & ((1u << n) - 1));
	b->bitbuf >>= n;
	b->bitcnt -= n;
	return v;
}

/* one symbol of a canonical code (Huffman codes are sent most significant bit first, one bit at a time) */
static int Decode (br_t *b, const short *cnt, const short *sym)
{
	int		len, code = 0, first = 0, index = 0, count;

	for (len = 1; len <= 15; len++)
	{
		if (!Need (b, 1))
			return NEEDMORE;
		code |= b->bitbuf & 1;
		b->bitbuf >>= 1;
		b->bitcnt--;
		count = cnt[len];
		if (code - count < first)
			return sym[index + (code - first)];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
	}
	return INF_ERR_CODE;
}

/* the tables for n code lengths; 0 when complete, < 0 over-subscribed, > 0 incomplete (codes left over) */
static int Construct (short *cnt, short *sym, const short *length, int n)
{
	short	offs[16];
	int		len, symbol, left;

	for (len = 0; len <= 15; len++)
		cnt[len] = 0;
	for (symbol = 0; symbol < n; symbol++)
		cnt[length[symbol]]++;
	if (cnt[0] == n)
		return 0;
	left = 1;
	for (len = 1; len <= 15; len++)
	{
		left <<= 1;
		left -= cnt[len];
		if (left < 0)
			return left;
	}
	offs[1] = 0;
	for (len = 1; len < 15; len++)
		offs[len + 1] = offs[len] + cnt[len];
	for (symbol = 0; symbol < n; symbol++)
		if (length[symbol])
			sym[offs[length[symbol]]++] = (short)symbol;
	return left;
}

static const short	len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const short	len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const short	dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073,
	4097, 6145, 8193, 12289, 16385, 24577 };
static const short	dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static const unsigned char	clen_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

static void FixedTables (inf_t *s)
{
	short	lengths[288];
	int		i;

	for (i = 0; i < 144; i++)
		lengths[i] = 8;
	for (; i < 256; i++)
		lengths[i] = 9;
	for (; i < 280; i++)
		lengths[i] = 7;
	for (; i < 288; i++)
		lengths[i] = 8;
	Construct (s->lencnt, s->lensym, lengths, 288);
	for (i = 0; i < 30; i++)
		lengths[i] = 5;
	Construct (s->distcnt, s->distsym, lengths, 30);
}

static int DynamicTables (inf_t *s, br_t *b)
{
	short	lengths[286 + 30];
	short	ccnt[16], csym[19];
	int		nlen, ndist, ncode, index, err, v;

	if ((nlen = Bits (b, 5)) < 0 || (ndist = Bits (b, 5)) < 0 || (ncode = Bits (b, 4)) < 0)
		return NEEDMORE;
	nlen += 257;
	ndist += 1;
	ncode += 4;
	if (nlen > 286 || ndist > 30)
		return INF_ERR_TABLE;
	for (index = 0; index < ncode; index++)
	{
		if ((v = Bits (b, 3)) < 0)
			return NEEDMORE;
		lengths[clen_order[index]] = (short)v;
	}
	for (; index < 19; index++)
		lengths[clen_order[index]] = 0;
	if (Construct (ccnt, csym, lengths, 19) != 0)
		return INF_ERR_TABLE;		// the code length code must be complete

	index = 0;
	while (index < nlen + ndist)
	{
		int		symbol, len, rep;

		symbol = Decode (b, ccnt, csym);
		if (symbol == NEEDMORE)
			return NEEDMORE;
		if (symbol < 0)
			return INF_ERR_TABLE;
		if (symbol < 16)
		{
			lengths[index++] = (short)symbol;
			continue;
		}
		len = 0;
		if (symbol == 16)
		{
			if (index == 0)
				return INF_ERR_TABLE;	// nothing to repeat
			len = lengths[index - 1];
			if ((rep = Bits (b, 2)) < 0)
				return NEEDMORE;
			rep += 3;
		}
		else if (symbol == 17)
		{
			if ((rep = Bits (b, 3)) < 0)
				return NEEDMORE;
			rep += 3;
		}
		else
		{
			if ((rep = Bits (b, 7)) < 0)
				return NEEDMORE;
			rep += 11;
		}
		if (index + rep > nlen + ndist)
			return INF_ERR_TABLE;
		while (rep--)
			lengths[index++] = (short)len;
	}
	if (lengths[256] == 0)
		return INF_ERR_TABLE;		// no end-of-block code

	err = Construct (s->lencnt, s->lensym, lengths, nlen);
	if (err < 0 || (err > 0 && nlen - s->lencnt[0] != 1))
		return INF_ERR_TABLE;		// incomplete is allowed only for a single code
	err = Construct (s->distcnt, s->distsym, lengths + nlen, ndist);
	if (err < 0 || (err > 0 && ndist - s->distcnt[0] != 1))
		return INF_ERR_TABLE;
	return 0;
}

/* gives win[flush..wpos) to the sink */
static int Flush (inf_t *s, inf_sink_t sink, void *ctx)
{
	if (s->wpos > s->flush)
	{
		if (sink && !sink (ctx, s->win + s->flush, s->wpos - s->flush))
			return 0;
	}
	if (s->wpos == INF_WINSIZE)
		s->wpos = 0;
	s->flush = s->wpos;
	return 1;
}

static int Put (inf_t *s, int c, inf_sink_t sink, void *ctx)
{
	s->win[s->wpos++] = (unsigned char)c;
	s->total++;
	if (s->wpos == INF_WINSIZE)
		return Flush (s, sink, ctx);
	return 1;
}

void Inf_Init (inf_t *s)
{
	memset (s, 0, offsetof (inf_t, win));
	s->mode = M_HEADER;
}

int Inf_Run (inf_t *s, const unsigned char *in, int inlen, int *used, int final, inf_sink_t sink, void *ctx)
{
	br_t	b, save;
	int		ret = INF_MORE;

	b.in = in;
	b.inlen = inlen;
	b.pos = 0;
	b.bitbuf = s->bitbuf;
	b.bitcnt = s->bitcnt;

	while (1)
	{
		// a match still being copied
		while (s->copylen > 0)
		{
			if (!Put (s, s->win[(s->wpos - s->copydist) & (INF_WINSIZE - 1)], sink, ctx))
			{
				ret = INF_ERR_SINK;
				goto out;
			}
			s->copylen--;
		}

		save = b;
		if (s->mode == M_DONE)
		{
			ret = INF_END;
			break;
		}
		if (s->mode == M_HEADER)
		{
			int		hdr = Bits (&b, 3), err;

			if (hdr == NEEDMORE)
				goto needmore;
			s->last = hdr & 1;
			hdr >>= 1;
			if (hdr == 0)
			{
				int		len, nlen;

				b.bitbuf = 0;		// stored: the rest of this byte is padding
				b.bitcnt = 0;
				if (b.pos + 4 > b.inlen)
					goto needmore;
				len = b.in[b.pos] | (b.in[b.pos + 1] << 8);
				nlen = b.in[b.pos + 2] | (b.in[b.pos + 3] << 8);
				b.pos += 4;
				if (len != (~nlen & 0xffff))
				{
					ret = INF_ERR_STORED;
					goto out;
				}
				s->stored = len;
				s->mode = M_STORED;
			}
			else if (hdr == 1)
			{
				FixedTables (s);
				s->mode = M_CODES;
			}
			else if (hdr == 2)
			{
				err = DynamicTables (s, &b);
				if (err == NEEDMORE)
					goto needmore;
				if (err < 0)
				{
					ret = err;
					goto out;
				}
				s->mode = M_CODES;
			}
			else
			{
				ret = INF_ERR_BLOCKTYPE;
				goto out;
			}
			continue;
		}
		if (s->mode == M_STORED)
		{
			while (s->stored > 0 && b.pos < b.inlen)
			{
				if (!Put (s, b.in[b.pos++], sink, ctx))
				{
					ret = INF_ERR_SINK;
					goto out;
				}
				s->stored--;
			}
			if (s->stored > 0)
			{
				// the bytes copied so far stay copied (no step to undo)
				ret = final ? INF_ERR_TRUNCATED : INF_MORE;
				break;
			}
			s->mode = s->last ? M_DONE : M_HEADER;
			continue;
		}

		// M_CODES: one literal, the end of the block, or one length with its distance
		{
			int		symbol, len, dsym, dist, e;

			symbol = Decode (&b, s->lencnt, s->lensym);
			if (symbol == NEEDMORE)
				goto needmore;
			if (symbol < 0)
			{
				ret = INF_ERR_CODE;
				goto out;
			}
			if (symbol < 256)
			{
				if (!Put (s, symbol, sink, ctx))
				{
					ret = INF_ERR_SINK;
					goto out;
				}
				continue;
			}
			if (symbol == 256)
			{
				s->mode = s->last ? M_DONE : M_HEADER;
				continue;
			}
			symbol -= 257;
			if (symbol >= 29)
			{
				ret = INF_ERR_CODE;
				goto out;
			}
			if ((e = Bits (&b, len_extra[symbol])) == NEEDMORE)
				goto needmore;
			len = len_base[symbol] + e;
			dsym = Decode (&b, s->distcnt, s->distsym);
			if (dsym == NEEDMORE)
				goto needmore;
			if (dsym < 0 || dsym >= 30)
			{
				ret = INF_ERR_CODE;
				goto out;
			}
			if ((e = Bits (&b, dist_extra[dsym])) == NEEDMORE)
				goto needmore;
			dist = dist_base[dsym] + e;
			if ((unsigned)dist > s->total)
			{
				ret = INF_ERR_DISTANCE;
				goto out;
			}
			s->copylen = len;
			s->copydist = dist;
			continue;
		}

needmore:
		b = save;			// the step did not happen
		ret = final ? INF_ERR_TRUNCATED : INF_MORE;
		break;
	}

out:
	s->bitbuf = b.bitbuf;
	s->bitcnt = b.bitcnt;
	if (used)
		*used = b.pos;
	if (ret >= 0 && !Flush (s, sink, ctx))
		ret = INF_ERR_SINK;
	if (ret < 0)
		s->mode = M_DONE;
	return ret;
}

typedef struct
{
	unsigned char	*out;
	int				cap, n;
} membuf_t;

static int MemSink (void *ctx, const unsigned char *data, int len)
{
	membuf_t	*m = ctx;

	if (len > m->cap - m->n)
		return 0;
	memcpy (m->out + m->n, data, len);
	m->n += len;
	return 1;
}

int Inf_Buffer (const unsigned char *in, int inlen, unsigned char *out, int outcap)
{
	inf_t		*s = malloc (sizeof(inf_t));
	membuf_t	m;
	int			ret, used;

	if (!s)
		return INF_ERR_SINK;
	Inf_Init (s);
	m.out = out;
	m.cap = outcap;
	m.n = 0;
	ret = Inf_Run (s, in, inlen, &used, 1, MemSink, &m);
	free (s);
	if (ret == INF_END)
		return m.n;
	return ret < 0 ? ret : INF_ERR_TRUNCATED;
}

const char *Inf_ErrorString (int code)
{
	switch (code)
	{
	case INF_MORE:			return "needs more data";
	case INF_END:			return "end of stream";
	case INF_ERR_TRUNCATED:	return "data cut short";
	case INF_ERR_BLOCKTYPE:	return "bad block type";
	case INF_ERR_STORED:	return "bad stored block length";
	case INF_ERR_TABLE:		return "bad code table";
	case INF_ERR_CODE:		return "bad code";
	case INF_ERR_DISTANCE:	return "distance too far back";
	case INF_ERR_SINK:		return "output refused (too large or write error)";
	}
	return "unknown error";
}

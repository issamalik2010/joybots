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
 * cl_inflate.h: a streaming decoder for raw DEFLATE data (RFC 1951, no zlib or gzip wrapper).
 * Our own code (written for this engine from the RFC; the table construction follows the canonical-code method RFC 1951 section 3.2.2 gives).
 * No engine dependency: cl_xdl.c uses it.
 *
 * Used for the compressed messages and files a kpded2 server sends to clients that announce "cmp=1" (see cl_xdl.h). Input can arrive in pieces
 * of any size: Inf_Run decodes what it can and keeps its place; a step (a block header, one symbol with its length and distance) that needs
 * bytes not given yet is not started, so the caller passes the same bytes again, plus the new ones, on the next call (*used says where to go on).
 */
#ifndef CL_INFLATE_H
#define CL_INFLATE_H

#define INF_WINSIZE		32768		// DEFLATE's largest distance

#define INF_MORE		0			// all it could do: give more input (or, with final set, the data was cut short: INF_ERR_TRUNCATED)
#define INF_END			1			// the final block ended; input after it is not read
#define INF_ERR_TRUNCATED	-1		// final input given and the stream did not end
#define INF_ERR_BLOCKTYPE	-2		// block type 3
#define INF_ERR_STORED		-3		// a stored block's length does not match its complement
#define INF_ERR_TABLE		-4		// bad dynamic code table (over-subscribed, incomplete, too many codes, no end-of-block code)
#define INF_ERR_CODE		-5		// a code that the table does not have, or a length or distance symbol that is not used
#define INF_ERR_DISTANCE	-6		// a distance that reaches before the start of the output
#define INF_ERR_SINK		-7		// the sink refused the output (full buffer, write error)

/* receives the output in pieces, in order; returns 0 to stop the decoder (INF_ERR_SINK) */
typedef int (*inf_sink_t) (void *ctx, const unsigned char *data, int len);

typedef struct
{
	unsigned		bitbuf;			// bits not used yet of the bytes already taken (fewer than 8 between steps)
	int				bitcnt;
	int				mode;			// what comes next: a block header, stored bytes, codes, or nothing (the end)
	int				last;			// the current block is the final one
	int				stored;			// bytes left in a stored block
	int				copylen;		// bytes of a match still to copy
	int				copydist;
	short			lencnt[16], lensym[288];	// literal/length code: number of codes of each length, symbols in code order
	short			distcnt[16], distsym[30];
	unsigned		total;			// bytes output so far
	int				wpos;			// next byte of the window; win[flush..wpos) is output not yet given to the sink
	int				flush;
	unsigned char	win[INF_WINSIZE];
} inf_t;

void Inf_Init (inf_t *s);

/*
 * Decodes from in[0..inlen). *used: bytes taken (the next call starts at in + *used). final: no input will follow these bytes.
 * Returns INF_MORE, INF_END or an INF_ERR_ code (the stream is then dead: Inf_Init it again for another).
 */
int Inf_Run (inf_t *s, const unsigned char *in, int inlen, int *used, int final, inf_sink_t sink, void *ctx);

/* one complete stream into out[0..outcap): the output size, or an INF_ERR_ code (INF_ERR_SINK when it does not fit) */
int Inf_Buffer (const unsigned char *in, int inlen, unsigned char *out, int outcap);

const char *Inf_ErrorString (int code);

#endif

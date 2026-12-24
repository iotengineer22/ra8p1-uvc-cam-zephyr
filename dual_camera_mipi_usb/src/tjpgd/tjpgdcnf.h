/*----------------------------------------------*/
/* TJpgDec System Configurations R0.03          */
/*----------------------------------------------*/

#define JD_SZBUF        512
/* Specifies size of stream input buffer */

#define JD_FORMAT       1
/* Specifies output pixel format:
/  0: RGB888 (24-bit/pix)
/  1: RGB565 (16-bit/pix)  <-- Direct match for RA8P1 GLCDC RGB565
/  2: Grayscale (8-bit/pix)
*/

#define JD_USE_SCALE    0
#define JD_TBLCLIP      1
#define JD_FASTDECODE   2
/* Level 2: 32-bit barrel shifter + 10-bit Huffman lookup table (fastest on Cortex-M85) */

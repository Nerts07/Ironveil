// The simple OpenGL calls that cross over together. Both halves of the driver read this list, so its order is their language.
//
// Only calls that Wine hands on as they are. Its Windows part gives textures other numbers, for example, so glBindTexture is not
// here, and it keeps notes about glEnable, glDisable, glDepthFunc and glShadeModel.
//
//   CALL(name, what it gets, words)    what it gets: whole numbers (I), numbers with a point (F), or the address of numbers (P)
//                                      words: 32-bit words in the list, for P behind the address
#pragma once

#define GL_CALLS(CALL) \
    CALL(glBegin, I, 1) CALL(glEnd, NONE, 0) \
    CALL(glVertex2f, FF, 2) CALL(glVertex3f, FFF, 3) CALL(glVertex4f, FFFF, 4) CALL(glVertex2i, II, 2) CALL(glVertex3i, III, 3) \
    CALL(glVertex2fv, P, 2) CALL(glVertex3fv, P, 3) CALL(glVertex4fv, P, 4) \
    CALL(glTexCoord2f, FF, 2) CALL(glTexCoord3f, FFF, 3) CALL(glTexCoord4f, FFFF, 4) CALL(glTexCoord2fv, P, 2) \
    CALL(glNormal3f, FFF, 3) CALL(glNormal3fv, P, 3) \
    CALL(glColor3f, FFF, 3) CALL(glColor4f, FFFF, 4) CALL(glColor3fv, P, 3) CALL(glColor4fv, P, 4) \
    CALL(glColor3ub, BBB, 3) CALL(glColor4ub, BBBB, 4) CALL(glColor4ubv, P, 1) \
    CALL(glMultiTexCoord2f, IFF, 3) CALL(glMultiTexCoord2fARB, IFF, 3) CALL(glMultiTexCoord2fv, IP, 3) CALL(glMultiTexCoord2fvARB, IP, 3) \
    CALL(glActiveTexture, I, 1) CALL(glActiveTextureARB, I, 1) \
    CALL(glBlendFunc, II, 2) CALL(glAlphaFunc, IF, 2) CALL(glDepthMask, B, 1) CALL(glColorMask, BBBB, 4) \
    CALL(glTexEnvf, IIF, 3) CALL(glTexEnvi, III, 3) CALL(glTexParameterf, IIF, 3) CALL(glTexParameteri, III, 3) \
    CALL(glCullFace, I, 1) CALL(glPolygonOffset, FF, 2) CALL(glFogf, IF, 2) CALL(glFogi, II, 2) \
    CALL(glMatrixMode, I, 1) CALL(glPushMatrix, NONE, 0) CALL(glPopMatrix, NONE, 0) CALL(glLoadIdentity, NONE, 0) \
    CALL(glLoadMatrixf, P, 16) CALL(glMultMatrixf, P, 16) CALL(glTranslatef, FFF, 3) CALL(glRotatef, FFFF, 4) CALL(glScalef, FFF, 3)

enum {
#define CALL(name, kind, words) kCall_##name,
    GL_CALLS(CALL)
#undef CALL
    kCallCount
};

// The list of one thread. It is written by the 32-bit half and carried out by the Mac half.
typedef struct {
    uint32_t used;  // bytes, with this word
    uint32_t words[65535];
} GLList;
#define GL_LIST_FULL (sizeof(GLList) - 256)

// What the 32-bit half can ask of the Mac half
enum { kAskStart, kAskNewList, kAskCarryOut, kAskCount };

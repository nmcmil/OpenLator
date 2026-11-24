// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#include "openlator_platform.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <limits.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>

int oe_linux_platform_available(void) {
    return 1;
}

int oe_linux_platform_write_rgba_png(
    const uint8_t *rgba,
    uint32_t width,
    uint32_t height,
    size_t row_stride,
    const char *path,
    char *error_message,
    size_t error_message_size
) {
    if (error_message != NULL && error_message_size > 0) error_message[0] = '\0';
    if (rgba == NULL || path == NULL || width == 0 || height == 0 ||
        width > INT_MAX || height > INT_MAX || row_stride < (size_t)width * 4 ||
        row_stride > INT_MAX) return 0;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_data(
        rgba, GDK_COLORSPACE_RGB, TRUE, 8, (int)width, (int)height,
        (int)row_stride, NULL, NULL
    );
    if (pixbuf == NULL) return 0;
    GError *error = NULL;
    const gboolean saved = gdk_pixbuf_save(pixbuf, path, "png", &error, NULL);
    if (!saved && error_message != NULL && error_message_size > 0 && error != NULL)
        g_strlcpy(error_message, error->message, error_message_size);
    g_clear_error(&error);
    g_object_unref(pixbuf);
    return saved ? 1 : 0;
}

static gboolean oe_png_write(const gchar *buffer,gsize count,GError **error,gpointer data) {
    int descriptor=GPOINTER_TO_INT(data);
    while (count>0) {
        ssize_t written=write(descriptor,buffer,MIN(count,(gsize)G_MAXSSIZE));
        if (written<0 && errno==EINTR) continue;
        if (written<=0) {
            const int code=written<0 ? errno : EIO;
            g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(code),"Could not write PNG: %s",g_strerror(code));
            return FALSE;
        }
        buffer+=written;count-=(gsize)written;
    }
    return TRUE;
}
int oe_linux_platform_write_rgba_png_fd(const uint8_t *rgba,uint32_t width,uint32_t height,
    size_t row_stride,int descriptor,char *error_message,size_t error_message_size) {
    if (error_message!=NULL && error_message_size>0) error_message[0]='\0';
    if (rgba==NULL || descriptor<0 || width==0 || height==0 || width>INT_MAX || height>INT_MAX ||
        row_stride<(size_t)width*4 || row_stride>INT_MAX) return 0;
    GdkPixbuf *pixbuf=gdk_pixbuf_new_from_data(rgba,GDK_COLORSPACE_RGB,TRUE,8,(int)width,(int)height,(int)row_stride,NULL,NULL);
    if (pixbuf==NULL) return 0;
    GError *error=NULL;
    const gboolean saved=gdk_pixbuf_save_to_callback(pixbuf,oe_png_write,GINT_TO_POINTER(descriptor),"png",&error,NULL);
    if (!saved && error!=NULL && error_message!=NULL && error_message_size>0) g_strlcpy(error_message,error->message,error_message_size);
    g_clear_error(&error);g_object_unref(pixbuf);
    return saved ? 1 : 0;
}

int oe_linux_platform_validate_artwork(const char *path) {
    if (path==NULL) return 0;
    int width=0,height=0;
    GdkPixbufFormat *format=gdk_pixbuf_get_file_info(path,&width,&height);
    if (format==NULL || width<=0 || height<=0 || width>16384 || height>16384 || (uint64_t)width*height>16*1024*1024) return 0;
    GError *error=NULL;
    GdkPixbuf *image=gdk_pixbuf_new_from_file_at_scale(path,384,512,TRUE,&error);
    const gboolean valid=image!=NULL;
    g_clear_object(&image);g_clear_error(&error);
    return valid ? 1 : 0;
}

int oe_linux_platform_lock_profile(const char *path) {
    if (path==NULL) {errno=EINVAL;return -2;}
    int descriptor=open(path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
    if (descriptor<0) return -2;
    struct stat info;
    int code=0;
    if (fstat(descriptor,&info)!=0) code=errno;
    else if (!S_ISREG(info.st_mode)) code=EINVAL;
    else if (info.st_uid!=geteuid()) code=EACCES;
    if (code==0 && flock(descriptor,LOCK_EX|LOCK_NB)==0) return descriptor;
    if (code==0) code=errno;
    close(descriptor);errno=code;
    return code==EWOULDBLOCK || code==EAGAIN ? -1 : -2;
}

idf_component_register(SRCS
        "touch8.c"
        "display.c"
#        "usb_device.c"
#        "usb_av.c"
#        "usb_descriptors.c"
#        "usb_dfr.c"

        INCLUDE_DIRS "./include"
        REQUIRES wt_bsp
        WHOLE_ARCHIVE)

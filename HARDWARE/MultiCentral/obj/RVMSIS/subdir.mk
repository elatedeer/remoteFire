################################################################################
# MRS Version: 1.9.1
# 自动生成的文件。不要编辑！
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
C:/Users/17912/Desktop/EXAM/SRC/RVMSIS/core_riscv.c 

OBJS += \
./RVMSIS/core_riscv.o 

C_DEPS += \
./RVMSIS/core_riscv.d 


# Each subdirectory must supply rules for building sources it contributes
RVMSIS/core_riscv.o: C:/Users/17912/Desktop/EXAM/SRC/RVMSIS/core_riscv.c
	@	@	riscv-none-embed-gcc -march=rv32imac -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mno-save-restore -Os -fmessage-length=0 -fsigned-char -ffunction-sections -fdata-sections -fno-common  -g -DDEBUG=1 -DCLK_OSC32K=0 -I"C:\Users\17912\Desktop\EXAM\SRC\Startup" -I"C:\Users\17912\Desktop\EXAM\BLE\MultiCentral\APP\include" -I"C:\Users\17912\Desktop\EXAM\BLE\MultiCentral\Profile\include" -I"C:\Users\17912\Desktop\EXAM\SRC\StdPeriphDriver\inc" -I"C:\Users\17912\Desktop\EXAM\BLE\HAL\include" -I"C:\Users\17912\Desktop\EXAM\SRC\Ld" -I"C:\Users\17912\Desktop\EXAM\BLE\LIB" -I"C:\Users\17912\Desktop\EXAM\SRC\RVMSIS" -std=gnu99 -MMD -MP -MF"$(@:%.o=%.d)" -MT"$(@)" -c -o "$@" "$<"
	@	@


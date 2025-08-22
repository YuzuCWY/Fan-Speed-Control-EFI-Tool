
// sub functions -- fan control
EFI_STATUS ReserveAndScanFans(FAN_SENSOR_CALIB *FanList, UINT8 *FanCount) {
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    IPMI_RESERVE_SDR_REPOSITORY_RESPONSE ReserveRes;
    UINT8 ReserveSize = sizeof(ReserveRes);
    IPMI_GET_SDR_REQUEST SdrReq;
    UINT8 SdrResBuf[255];
    UINT8 SdrResLen;
    UINT16 RecordId = 0;
    UINT16 NextId;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *SimpleFs;
    EFI_FILE_PROTOCOL *Root, *File;
    CHAR8 LogBuf[256];
    UINTN LogLen;

    Status = gBS->LocateProtocol(&gEfiSimpleFileSystemProtocolGuid, NULL, (VOID **)&SimpleFs);
    if (EFI_ERROR(Status)) return Status;

    Status = SimpleFs->OpenVolume(SimpleFs, &Root);
    if (EFI_ERROR(Status)) return Status;

    Status = Root->Open(
        Root, &File,
        L"fans_sensor_spd.txt",
        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
        0
    );
    if (EFI_ERROR(Status)) return Status;

    *FanCount = 0;

    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) return Status;

    Status = Ipmi->SendIpmiCommand(
        Ipmi,
        IPMI_NETFN_STORAGE, 0,
        IPMI_STORAGE_RESERVE_SDR_REPOSITORY,
        NULL, 0,
        (UINT8*)&ReserveRes,
        &ReserveSize
    );
    if (EFI_ERROR(Status)) return Status;

    do {
        ZeroMem(&SdrReq, sizeof(SdrReq));
        ZeroMem(SdrResBuf, sizeof(SdrResBuf));
        SdrResLen = sizeof(SdrResBuf);

        SdrReq.ReservationId = *(UINT16*)ReserveRes.ReservationId;
        SdrReq.RecordId = RecordId;
        SdrReq.RecordOffset = 0;
        SdrReq.BytesToRead = sizeof(SdrResBuf);

        Status = Ipmi->SendIpmiCommand(
            Ipmi,
            IPMI_NETFN_STORAGE, 0,
            IPMI_STORAGE_GET_SDR,
            (UINT8*)&SdrReq,
            sizeof(SdrReq),
            SdrResBuf,
            &SdrResLen
        );
        if (EFI_ERROR(Status)) break;

        IPMI_GET_SDR_RESPONSE *SdrRes = (IPMI_GET_SDR_RESPONSE*)SdrResBuf;
        NextId = SdrRes->NextRecordId;
        UINT8 Type = SdrRes->RecordData.SensorHeader.RecordType;

        if ((Type == 0x01 || Type == 0x02) && *FanCount < MAX_FAN_COUNT) {
            IPMI_SDR_RECORD_STRUCT_1 *R = &SdrRes->RecordData.SensorType1;

            LogLen = AsciiSPrint(LogBuf, sizeof(LogBuf),
                "ID=0x%04x SN=0x%02x Type=0x%02x Unit=0x%02x M=%d B=%d RExp=%d BExp=%d UpperNR=%d UpperC=%d UpperNC=%d LowerNR=%d LowerC=%d LowerNC=%d NameLen=%d Name=%a\r\n",
                R->RecordId, R->SensorNumber, R->SensorType, R->UnitType,
                ((R->MHiTolerance.Bits.MHi << 8) | R->MLo),
                ((R->BHiAccuracyLo.Bits.BHi << 8) | R->BLo),
                R->RExpBExp.Bits.RExp,
                R->RExpBExp.Bits.BExp,
                R->UpperNonRecoverThreshold,
                R->UpperCriticalThreshold,
                R->UpperNonCriticalThreshold,
                R->LowerNonRecoverThreshold,
                R->LowerCriticalThreshold,
                R->LowerNonCriticalThreshold,
                R->IdStringLength,
                R->AsciiIdString
            );
            File->Write(File, &LogLen, LogBuf);

            if (R->SensorType == 0x04 && R->UnitType == 0x12) {
                FAN_SENSOR_CALIB *Fan = &FanList[*FanCount];
                Fan->SensorNumber = R->SensorNumber;
                Fan->M  = ((R->MHiTolerance.Bits.MHi << 8) | R->MLo);
                Fan->B  = ((R->BHiAccuracyLo.Bits.BHi << 8) | R->BLo);
                Fan->RExp = R->RExpBExp.Bits.RExp;
                Fan->BExp = R->RExpBExp.Bits.BExp;

                if (Fan->RExp & 0x08) Fan->RExp |= 0xF0;
                if (Fan->BExp & 0x08) Fan->BExp |= 0xF0;

                (*FanCount)++;
            }
        }

        RecordId = NextId;
    } while (RecordId != 0xFFFF);

    File->Close(File);
    return EFI_SUCCESS;
}


// Main fan speed reader and logger
EFI_STATUS fanspeed(VOID) {
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *SimpleFs;
    EFI_FILE_PROTOCOL *Root, *File;
    CHAR16 *FileName = L"333.txt";
    CHAR8 LogBuf[128];
    UINTN LogLen;
    UINT8 ReqBuf[1];
    UINT8 RspBuf[6];
	UINT8 SensorNumber;

    UINT8 ReqSize = 1;
    UINT8 RspSize;
    UINT8 FoundCount = 0;
	FAN_SENSOR_CALIB FanList[MAX_FAN_COUNT];
    UINT8 FanCount = 0;

    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) return Status;

    Status = gBS->LocateProtocol(&gEfiSimpleFileSystemProtocolGuid, NULL, (VOID **)&SimpleFs);
    if (EFI_ERROR(Status)) return Status;

    Status = SimpleFs->OpenVolume(SimpleFs, &Root);
    if (EFI_ERROR(Status)) return Status;

    Status = Root->Open(
        Root, &File,
        FileName,
        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
        0
    );
    if (EFI_ERROR(Status)) return Status;

    Status = ReserveAndScanFans(FanList, &FanCount);
    if (EFI_ERROR(Status) || FanCount == 0) {
        LogLen = AsciiSPrint(LogBuf, sizeof(LogBuf),
            "[ERR] No fan sensors found: %r\r\n", Status);
        File->Write(File, &LogLen, LogBuf);
        File->Close(File);
        return EFI_NOT_FOUND;
    }
	
	for (UINTN i = 0; i < FanCount; i++) {
		SensorNumber = FanList[i].SensorNumber;
		ReqBuf[0] = SensorNumber;
		RspSize = sizeof(RspBuf);

		Status = Ipmi->SendIpmiCommand(
			Ipmi,
			IPMI_NETFN_SENSOR_EVENT,
			0,
			IPMI_SENSOR_COMMAND_GET_SENSOR_READING,
			ReqBuf,
			ReqSize,
			RspBuf,
			&RspSize
		);

		if (!EFI_ERROR(Status) && RspBuf[0] == 0x00) {
			double Rpm = decodeFanReading(
			RspBuf[1],
			FanList[i].M,
			FanList[i].B,
			FanList[i].RExp,
			FanList[i].BExp
			);

			LogLen = AsciiSPrint(LogBuf, sizeof(LogBuf),
				"FAN 0x%02x: Raw=%3d -> %5d RPM  Status=0x%02x\r\n",
				SensorNumber, RspBuf[1], (INTN)Rpm, RspBuf[2]);

			File->Write(File, &LogLen, LogBuf);
			FoundCount++;
		}
	}


    LogLen = AsciiSPrint(LogBuf, sizeof(LogBuf),
        "\r\nTotal fans read: %d\r\n", FoundCount);
    File->Write(File, &LogLen, LogBuf);
    File->Close(File);

    Print(L"[OK] %d fans written to 333.txt\n", FoundCount);
    return EFI_SUCCESS;
}

EFI_STATUS setfanauto(VOID)
{
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    UINT8 ReqBuf[8];
    UINT8 RspBuf[4];
    UINT8 ReqLen = sizeof(ReqBuf);
    UINT8 RspLen = sizeof(RspBuf);

    // Step 1: Locate IPMI transport protocol
    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] Failed to locate IPMI protocol: %r\n", Status);
        return Status;
    }

    // Step 2: Prepare request for auto mode
    ReqBuf[0] = 0x00;  // Fan Mode: Auto
    ReqBuf[1] = 0x00;  // Protection: Disabled (can also use 0x01 to enable)
    for (UINTN i = 2; i < 8; i++) {
        ReqBuf[i] = 0x00;  // Not used in auto mode, just zeroed
    }

    // Step 3: Send IPMI command
    Status = Ipmi->SendIpmiCommand(
        Ipmi,
        0x3C,  // NetFn
        0x00,  // LUN
        0x3E,  // Command: Set Fan Mode
        ReqBuf,
        ReqLen,
        RspBuf,
        &RspLen
    );

    // Step 4: Handle response
    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] IPMI command failed: %r\n", Status);
        return Status;
    }

    if (RspBuf[0] != 0x00) {
        Print(L"[ERROR] BMC returned error code: 0x%02x\n", RspBuf[0]);
        return EFI_DEVICE_ERROR;
    }

    Print(L"[OK] Fan mode set to AUTO.\n");
    return EFI_SUCCESS;
}


EFI_STATUS EnsureFanManualMode(VOID)
{
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    UINT8 ReqBuf[8];
    UINT8 RspBuf[16];
    UINT8 ReqLen = sizeof(ReqBuf);
    UINT8 RspLen;

    // Step 1: Locate IPMI
    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) return Status;

    // Step 2: Set to manual mode with dummy PWM
    ReqBuf[0] = 0x01; // Manual
    ReqBuf[1] = 0x00; // Protection disabled
    for (UINTN i = 2; i < 8; i++) ReqBuf[i] = 0x00;

    RspLen = sizeof(RspBuf);
    Status = Ipmi->SendIpmiCommand(
        Ipmi, 0x3C, 0, 0x3E,
        ReqBuf, ReqLen, RspBuf, &RspLen
    );
    if (EFI_ERROR(Status) || RspBuf[0] != 0x00) {
        Print(L"[ERROR] Set manual mode failed: %r CC=0x%02x\n", Status, RspBuf[0]);
        return EFI_DEVICE_ERROR;
    }

    // Step 3: Confirm fan mode is Manual (0x01)
    for (UINTN Retry = 0; Retry < 5; Retry++) {
        gBS->Stall(100 * 1000); // 100ms delay

        UINT8 CheckBuf[16];
        UINT8 CheckLen = sizeof(CheckBuf);
        Status = Ipmi->SendIpmiCommand(
            Ipmi, 0x3C, 0, 0x3F,
            NULL, 0, CheckBuf, &CheckLen
        );

        if (!EFI_ERROR(Status) && CheckBuf[0] == 0x00 && CheckBuf[1] == 0x01) {
            gBS->Stall(1000 * 1000); // 100ms delay
            Print(L"[INFO] Fan is in Manual mode (checked %u time(s))\n", Retry + 1);
            return EFI_SUCCESS;
        }
    }

    Print(L"[ERROR] Timeout: Fan did not enter Manual mode.\n");
    return EFI_TIMEOUT;
}




//OK for entering the speed in percentage
EFI_STATUS setfanspd(CHAR16 *DutyStr)
{
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    UINT8 ReqBuf[8];
    UINT8 RspBuf[4];
    UINT8 ReqLen = sizeof(ReqBuf);
    UINT8 RspLen = sizeof(RspBuf);
    UINTN Duty;
    UINT8 PwmValue;

    // Check for NULL or empty string
    if (DutyStr == NULL || *DutyStr == L'\0') {
        Print(L"[ERROR] No duty value provided.\n");
        return EFI_INVALID_PARAMETER;
    }

    // Convert hex or decimal string to integer
    Duty = StrDecimalToUintn(DutyStr);


    // Range check: only accept 1–100
    if (Duty < 1 || Duty > 100) {
        Print(L"[ERROR] Invalid duty value: %u. Must be in range 1–100.\n", Duty);
        return EFI_INVALID_PARAMETER;
    }

    // Convert percent to 0–64 PWM register value
    PwmValue = (UINT8)Duty;
    Print(L"[DEBUG] Fan Duty = %u%% → PWM = 0x%02X\n", Duty, PwmValue);


    // Locate IPMI protocol
    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] Failed to locate IPMI protocol: %r\n", Status);
        return Status;
    }

    // Ensure fan is in Manual mode before setting duty
    Status = EnsureFanManualMode();
    if (EFI_ERROR(Status)) return Status;


    // Prepare fan command
    ReqBuf[0] = 0x01;  // Manual mode
    ReqBuf[1] = 0x00;  // Protection disabled
    for (UINTN i = 2; i < 8; i++) {
        ReqBuf[i] = PwmValue;
        Print(L"[DEBUG] PwmValue = %u%% \n", PwmValue);
    }

    // Send IPMI command
    Status = Ipmi->SendIpmiCommand(
        Ipmi,
        0x3C,  // NetFn
        0,     // LUN
        0x3E,  // Command: Set Fan Mode
        ReqBuf,
        ReqLen,
        RspBuf,
        &RspLen
    );
    
    // Send IPMI command
    Status = Ipmi->SendIpmiCommand(
        Ipmi,
        0x3C,  // NetFn
        0,     // LUN
        0x3E,  // Command: Set Fan Mode
        ReqBuf,
        ReqLen,
        RspBuf,
        &RspLen
    );

    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] IPMI command failed: %r\n", Status);
        return Status;
    }

    if (RspBuf[0] != 0x00) {
        Print(L"[ERROR] BMC returned error code: 0x%02x\n", RspBuf[0]);
        return EFI_DEVICE_ERROR;
    }

    // Print(L"[OK] Fan set to %u%% (%u/64 PWM).\n", Duty, PwmValue);
    return EFI_SUCCESS;
}

EFI_STATUS setsinglefanspd(UINT8 GroupIndex, CHAR16 *DutyStr)
{
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    UINT8 ReqBuf[8];
    UINT8 RspBuf[4];
    UINT8 ReqLen = sizeof(ReqBuf);
    UINT8 RspLen = sizeof(RspBuf);
    UINTN Duty;
    UINT8 PwmValue;

    if (DutyStr == NULL || *DutyStr == L'\0') {
        Print(L"[ERROR] No duty value provided.\n");
        return EFI_INVALID_PARAMETER;
    }

    Duty = StrDecimalToUintn(DutyStr);
    if (Duty < 1 || Duty > 100) {
        Print(L"[ERROR] Invalid duty value: %u. Must be in range 1–100.\n", Duty);
        return EFI_INVALID_PARAMETER;
    }

    PwmValue = (UINT8)Duty;
    Print(L"[DEBUG] Fan Duty = %u%% → PWM = 0x%02X\n", Duty, PwmValue);

    if (GroupIndex >= 6) {
        Print(L"[ERROR] Invalid PWM group index: %u (must be 0–5)\n", GroupIndex);
        return EFI_INVALID_PARAMETER;
    }

    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] Failed to locate IPMI protocol: %r\n", Status);
        return Status;
    }

    ReqBuf[0] = 0x01;  // Manual mode
    ReqBuf[1] = 0x00;  // Protection disabled
    for (UINTN i = 0; i < 6; i++) {
        ReqBuf[2 + i] = (i == GroupIndex) ? PwmValue : 0x00;
    }

    Status = Ipmi->SendIpmiCommand(
        Ipmi,
        0x3C,
        0,
        0x3E,
        ReqBuf,
        ReqLen,
        RspBuf,
        &RspLen
    );

    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] IPMI command failed: %r\n", Status);
        return Status;
    }

    if (RspBuf[0] != 0x00) {
        Print(L"[ERROR] BMC returned error code: 0x%02x\n", RspBuf[0]);
        return EFI_DEVICE_ERROR;
    }

    Print(L"[OK] PWM Group %u set to %u%%.\n", GroupIndex, Duty);
    return EFI_SUCCESS;
}


EFI_STATUS fanmode(VOID){
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    UINT8 ReqBuf[1] = {0};
    UINT8 RspBuf[16];
    UINT8 RspLen = sizeof(RspBuf);


    // Locate IPMI transport protocol
    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] Failed to locate IPMI protocol: %r\n", Status);
        return Status;
    }

    // Send IPMI command
    RspLen = sizeof(RspBuf);
    Status = Ipmi->SendIpmiCommand(
        Ipmi,
        0x3C,  // NetFn
        0,     // LUN
        0x3F,  // Cmd: get Fan Mode
        ReqBuf,
        0,
        RspBuf,
        &RspLen
    );  

    if (EFI_ERROR(Status) || RspBuf[0] != 0x00) {
        Print(L"Failed to get fan mode: %r, Completion Code: %02x\n", Status, RspBuf[0]);
        return Status;
    } 

    // Parse the response
    UINT8 FanMode = RspBuf[1];
    UINT8 ProtectionStatus = RspBuf[2];

    // Display Fan Mode
    Print(L"Fan Mode         : %s\n", (FanMode == 0x00) ? L"Auto" : L"Manual");

    // Display Protection Status
    Print(L"Protection       : %s\n", (ProtectionStatus == 0x00) ? L"Disabled" : L"Enabled");

    // Display Current PWM duty for groups 0-5
    Print(L"Current PWM Duty :\n");
    for (UINTN i = 0; i < 6; i++) {
        Print(L"  Group %d : %3d%%\n", i, RspBuf[3 + i]);
    }

    // Display Manual PWM duty for groups 0-5
    Print(L"Manual PWM Duty  :\n");
    for (UINTN i = 0; i < 6; i++) {
        Print(L"  Group %d : %3d%%\n", i, RspBuf[9 + i]);
    }

    return EFI_SUCCESS;
}

EFI_STATUS fanpwm(VOID)
{
    EFI_STATUS Status;
    EFI_IPMI_TRANSPORT *Ipmi;
    UINT8 ReqBuf[2];
    UINT8 RspBuf[3];
    UINT8 ReqLen = sizeof(ReqBuf);
    UINT8 RspLen = sizeof(RspBuf);

    // Locate IPMI protocol
    Status = gBS->LocateProtocol(&gEfiDxeIpmiTransportProtocolGuid, NULL, (VOID **)&Ipmi);
    if (EFI_ERROR(Status)) {
        Print(L"[ERROR] Failed to locate IPMI protocol: %r\n", Status);
        return Status;
    }

    Print(L"[INFO] Reading PWM values for onboard fan groups (0–5):\n");

    for (UINT8 pwmId = 0; pwmId < 6; pwmId++) {
        ReqBuf[0] = 0x00;       // Fan type: onboard
        ReqBuf[1] = pwmId;      // PWM group number

        RspLen = sizeof(RspBuf);
        Status = Ipmi->SendIpmiCommand(
            Ipmi,
            0x3A,  // NetFn: OEM
            0,     // LUN
            0x20,  // Cmd: Get PWM
            ReqBuf,
            ReqLen,
            RspBuf,
            &RspLen
        );

        if (EFI_ERROR(Status)) {
            Print(L"[ERROR] Failed to get PWM for group %u: %r\n", pwmId, Status);
            continue;
        }

        if (RspBuf[0] != 0x00) {
            Print(L"[ERROR] BMC returned error code for group %u: 0x%02x\n", pwmId, RspBuf[0]);
            continue;
        }

        Print(L"  PWM Group %u: Duty = %3u%%\n", pwmId, RspBuf[1]);
    }

    return EFI_SUCCESS;
}

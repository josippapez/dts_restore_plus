//! Experimental native HEVC RPU-only CMv4.0 append.
//! No container manipulation, profile conversion, decoding or audio operations.
use dolby_vision::rpu::{
    dovi_rpu::DoviRpu,
    extension_metadata::{
        blocks::{ExtMetadataBlock, ExtMetadataBlockLevel3, ExtMetadataBlockLevel9, ExtMetadataBlockLevel11},
        CmV40DmData, DmData, WithExtMetadataBlocks,
    },
};
const MAX_NAL: usize = 65536;
const CMV40_ALL: u32 = 1;
const CMV40_NO_L2: u32 = 2;

fn augment(nal: &[u8], mode: u32) -> Option<Option<Vec<u8>>> {
    if !matches!(mode, CMV40_ALL | CMV40_NO_L2) { return Some(None); }
    // Called with the HEVC UNSPEC62 NAL header, not an Annex B start code.
    if nal.len() < 27 || nal.len() > MAX_NAL || !nal.starts_with(&[0x7c, 0x01]) { return None; }
    let mut rpu = DoviRpu::parse_unspec62_nalu(nal).ok()?;
    if !matches!(rpu.dovi_profile, 5 | 7 | 8) { return Some(None); }
    let Some(dm) = rpu.vdr_dm_data.as_mut() else { return Some(None); };
    if dm.cmv40_metadata.is_some() { return Some(None); }
    // Selective mode is strictly block-presence based, not trim value based.
    // Zero/neutral L2 blocks are still authored L2 and must be preserved.
    if mode == CMV40_NO_L2 {
        match dm.cmv29_metadata.as_ref() {
            Some(DmData::V29(meta)) if !meta.blocks_ref().iter().any(|block| block.level() == 2) => {},
            _ => return Some(None),
        }
    }
    // Same limited, neutral extension as the existing Origin append, deliberately
    // preserving all of CMv2.9 and the original profile, mapping and residual flags.
    // Do not synthesize L8 or translate creative trims at this stage.
    let mut ext = CmV40DmData::new_with_l254_402();
    ext.add_block(ExtMetadataBlock::Level3(ExtMetadataBlockLevel3::default())).ok()?;
    ext.add_block(ExtMetadataBlock::Level9(ExtMetadataBlockLevel9::default_dci_p3())).ok()?;
    ext.add_block(ExtMetadataBlock::Level11(ExtMetadataBlockLevel11 {
        content_type: 1, whitepoint: 0, reference_mode_flag: false,
        reserved_byte2: 0, reserved_byte3: 0,
    })).ok()?;
    dm.cmv40_metadata = Some(DmData::V40(ext));
    rpu.modified = true;
    let out = rpu.write_hevc_unspec62_nalu().ok()?;
    if out.len() > MAX_NAL { return None; }
    Some(Some(out))
}

/// >0 = replacement NAL length; 0 = use original NAL unchanged; -1 = invalid
/// input, serialization failure, or insufficient output buffer. Never changes
/// input or output bytes on 0 or -1. Caller supplies the complete NAL (no prefix).
/// # Safety
/// src and dst must be valid non-overlapping regions of len and cap bytes.
#[no_mangle]
pub unsafe extern "C" fn native_cmv40_append(src: *const u8, len: usize,
    dst: *mut u8, cap: usize) -> isize {
    native_cmv40_append_mode(src, len, dst, cap, CMV40_ALL)
}

/// Same contract as native_cmv40_append; modes: 0=off, 1=all, 2=no L2.
/// Unknown modes leave input untouched. Parser checks the setting once per stream.
/// # Safety
/// src and dst must be valid non-overlapping regions of len and cap bytes.
#[no_mangle]
pub unsafe extern "C" fn native_cmv40_append_mode(src: *const u8, len: usize,
    dst: *mut u8, cap: usize, mode: u32) -> isize {
    if src.is_null() || dst.is_null() || len > MAX_NAL || len < 27 { return -1; }
    if !matches!(mode, CMV40_ALL | CMV40_NO_L2) { return 0; }
    // Stay fail-open at the C ABI even if a parser bug panics.
    let result = std::panic::catch_unwind(|| augment(std::slice::from_raw_parts(src, len), mode));
    match result {
        Ok(Some(Some(bytes))) if bytes.len() <= cap => {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), dst, bytes.len());
            bytes.len() as isize
        },
        Ok(Some(None)) => 0,
        _ => -1,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use dolby_vision::rpu::extension_metadata::blocks::ExtMetadataBlockLevel2;
    const FIXTURES: &[(&str, &[u8], u8)] = &[
        ("P5", include_bytes!("../tests/fixtures/p5_orig.bin"), 5),
        ("P8", include_bytes!("../tests/fixtures/p8_orig.bin"), 8),
        ("P7 MEL", include_bytes!("../tests/fixtures/mel_orig.bin"), 7),
        ("P7 FEL", include_bytes!("../tests/fixtures/fel_orig.bin"), 7),
    ];
    fn run(nal: &[u8], capacity: usize) -> (isize, Vec<u8>) {
        let mut dest = vec![0x5a; capacity.max(1)];
        let n = unsafe {native_cmv40_append(nal.as_ptr(), nal.len(), dest.as_mut_ptr(), capacity)};
        if n <= 0 { assert!(dest.iter().all(|b| *b == 0x5a)); }
        dest.truncate(n.max(0) as usize);
        (n,dest)
    }
    fn legacy(raw: &[u8]) -> DoviRpu {
        let mut rpu = DoviRpu::parse_unspec62_nalu(raw).unwrap();
        rpu.vdr_dm_data.as_mut().unwrap().cmv40_metadata = None;
        rpu.modified = true;
        rpu
    }
    #[test]
    fn preserves_all_original_fields_and_profile() {
        for (name, raw, profile) in FIXTURES {
            let mut original = legacy(raw);
            let nal = original.write_hevc_unspec62_nalu().unwrap();
            // Reparse the serialized original to compare its actual encoded state.
            original = DoviRpu::parse_unspec62_nalu(&nal).unwrap();
            let (n,out) = run(&nal,MAX_NAL);
            assert!(n > 0, "{name}");
            let mut converted = DoviRpu::parse_unspec62_nalu(&out).unwrap();
            assert_eq!(converted.dovi_profile,*profile, "{name}");
            assert_eq!(format!("{:?}", converted.header), format!("{:?}", original.header), "{name}");
            assert_eq!(format!("{:?}", converted.rpu_data_mapping),format!("{:?}",original.rpu_data_mapping),"{name}");
            assert_eq!(format!("{:?}",converted.el_type),format!("{:?}",original.el_type),"{name}");
            assert_eq!(converted.remaining,original.remaining,"{name}");
            let dm = converted.vdr_dm_data.as_mut().unwrap();
            let Some(DmData::V40(ext)) = dm.cmv40_metadata.take() else {panic!("missing CMv4")};
            assert_eq!(ext.blocks_ref().iter().map(|b|b.level()).collect::<Vec<_>>(),vec![3,9,11,254]);
            assert_eq!(format!("{:?}",converted.vdr_dm_data),format!("{:?}",original.vdr_dm_data),"{name}");
            assert_eq!(run(&out,MAX_NAL).0,0, "{name}");
            eprintln!("{name}: {} -> {} bytes; profile, header, mapping, EL state, legacy metadata unchanged",nal.len(),out.len());
        }
    }
    #[test]
    fn authored_cmv40_is_unchanged_for_all_profiles() {
        let ref_rpu = DoviRpu::parse_unspec62_nalu(include_bytes!("../tests/fixtures/cmv40_orig.bin")).unwrap();
        let authored = ref_rpu.vdr_dm_data.unwrap().cmv40_metadata;
        assert!(authored.is_some());
        for (_,raw,_) in FIXTURES {
            let mut rpu=legacy(raw);
            rpu.vdr_dm_data.as_mut().unwrap().cmv40_metadata = authored.clone();
            let nal = rpu.write_hevc_unspec62_nalu().unwrap();
            assert_eq!(run(&nal,MAX_NAL).0,0);
        }
    }
    #[test]
    fn authored_l2_is_retained_not_translated() {
        for (_,raw,_) in FIXTURES {
            let mut rpu=legacy(raw);
            let dm=rpu.vdr_dm_data.as_mut().unwrap();
            dm.remove_metadata_level(2);
            let mut trim=ExtMetadataBlockLevel2::from_nits(100);
            trim.trim_offset=2000;
            trim.trim_slope=2100;
            dm.add_metadata_block(ExtMetadataBlock::Level2(trim)).unwrap();
            let nal=rpu.write_hevc_unspec62_nalu().unwrap();
            let (_,out)=run(&nal,MAX_NAL);
            let mut after=DoviRpu::parse_unspec62_nalu(&out).unwrap();
            after.vdr_dm_data.as_mut().unwrap().cmv40_metadata=None;
            assert_eq!(format!("{:?}",after.vdr_dm_data),format!("{:?}",rpu.vdr_dm_data));
        }
    }
    fn run_mode(nal: &[u8], mode: u32) -> (isize, Vec<u8>) {
        let mut dest = vec![0x5a; MAX_NAL];
        let n = unsafe { native_cmv40_append_mode(nal.as_ptr(), nal.len(),
            dest.as_mut_ptr(), dest.len(), mode) };
        if n <= 0 { assert!(dest.iter().all(|b| *b == 0x5a)); }
        dest.truncate(n.max(0) as usize);
        (n, dest)
    }
    #[test]
    fn selective_mode_preserves_l2_and_appends_only_in_its_absence() {
        for (name, raw, _) in FIXTURES {
            let mut rpu = legacy(raw);
            let dm = rpu.vdr_dm_data.as_mut().unwrap();
            dm.remove_metadata_level(2);
            let no_l2 = rpu.write_hevc_unspec62_nalu().unwrap();
            let (n, selective) = run_mode(&no_l2, CMV40_NO_L2);
            assert!(n > 0, "{name}");
            assert_eq!(selective, run(&no_l2, MAX_NAL).1, "{name}");
            let dm = rpu.vdr_dm_data.as_mut().unwrap();
            dm.add_metadata_block(ExtMetadataBlock::Level2(
                ExtMetadataBlockLevel2::from_nits(100))).unwrap();
            let with_l2 = rpu.write_hevc_unspec62_nalu().unwrap();
            assert_eq!(run_mode(&with_l2, CMV40_NO_L2).0, 0, "{name}");
            assert!(run_mode(&with_l2, CMV40_ALL).0 > 0, "{name}");
            assert_eq!(run_mode(&selective, CMV40_NO_L2).0, 0, "{name}");
            assert_eq!(run_mode(&no_l2, 0).0, 0, "{name}");
            assert_eq!(run_mode(&no_l2, 999).0, 0, "{name}");
        }
    }
    #[test]
    fn invalid_or_short_destination_fails_open() {
        let nal=legacy(FIXTURES[0].1).write_hevc_unspec62_nalu().unwrap();
        assert_eq!(run(&nal,1).0,-1);
        assert_eq!(run(&nal[..26],MAX_NAL).0,-1);
        let mut invalid=nal.clone(); invalid[1]=0;
        assert_eq!(run(&invalid,MAX_NAL).0,-1);
        invalid=nal.clone(); let last=invalid.len()-4; invalid[last]^=1;
        assert_eq!(run(&invalid,MAX_NAL).0,-1);
    }
}

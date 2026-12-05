# Stadium sources

<!-- BEGIN LEDGER -->
| Asset | Source | Archive | Bytes | SHA-256 | Licence | Used for |
|---|---|---|---:|---|---|---|
| [Asphalt031](https://ambientcg.com/a/Asphalt031) | ambientCG | `4K-JPG` | 113,286,722 | `e99ee3ba620db52b6a36268a34300d677fc142984a172fd3b64f909eb11ed853` | CC0 1.0 | tarmac walkway and car park |
| [Bricks097](https://ambientcg.com/a/Bricks097) | ambientCG | `2K-JPG` | 15,930,202 | `0c4ea4f9ba8373ba9a6f12b0f92a2b1859686e8c670f44616b38be095f65b71f` | CC0 1.0 | brick for boundary walls and houses |
| [Concrete034](https://ambientcg.com/a/Concrete034) | ambientCG | `4K-JPG` | 39,352,652 | `eb6cea24b345a11b3b6e74d6d76e3fa28bdcbe1904642292732d4eddf80d0577` | CC0 1.0 | smooth cast concrete: walls, risers, fascias |
| [Concrete037](https://ambientcg.com/a/Concrete037) | ambientCG | `4K-JPG` | 132,440,596 | `62ffe1f9d306f24a9e081a0b78f4d990637d70b54b4fb3e58d96cb8681094e7a` | CC0 1.0 | fine-aggregate concrete: terrace treads, floors, aprons |
| [CorrugatedSteel005](https://ambientcg.com/a/CorrugatedSteel005) | ambientCG | `4K-JPG` | 69,440,303 | `3b4f69ac7d73cbb8c5add8e57f8d4cd6e1d6900ddd04841233efd362d84f3b9c` | CC0 1.0 | profiled roof sheeting with fixings |
| [Metal038](https://ambientcg.com/a/Metal038) | ambientCG | `4K-JPG` | 73,318,041 | `bf0ac6bc6fd49af7778bcc2d64e70773b8a54448e8db7261030f9c9afe3ae867` | CC0 1.0 | dark scratched hot-dip galvanised steel |
| [Metal049A](https://ambientcg.com/a/Metal049A) | ambientCG | `4K-JPG` | 24,659,613 | `bedfd478631139664c79a9ca0ae1eb489884ebc7b8e7764c80e441ec19ba716b` | CC0 1.0 | white painted aluminium, fascia and signs |
| [Metal052A](https://ambientcg.com/a/Metal052A) | ambientCG | `4K-JPG` | 23,835,813 | `9a0441cebee85a7012528a9a80de5fac2568309b84a2dc29fbf04c8cdb9902f4` | CC0 1.0 | light zinc / painted steel base |
| [PaintedPlaster017](https://ambientcg.com/a/PaintedPlaster017) | ambientCG | `2K-JPG` | 14,871,615 | `a61330b10b1aa58410f8b60632f667e7a6d84d521bbd85cec4c4de7136d282d2` | CC0 1.0 | rendered / painted blockwork |
| [Plastic011](https://ambientcg.com/a/Plastic011) | ambientCG | `2K-JPG` | 14,353,850 | `ba27faabdea6500fdc7bbee218782ee0592e6deecf77198be713f3737de2d39c` | CC0 1.0 | moulded seat plastic micro-surface |
| [Wood049](https://ambientcg.com/a/Wood049) | ambientCG | `2K-JPG` | 23,170,632 | `a9dd578788a1e05434d126f5cb66b15520f98f5108ac535790145905fc176c54` | CC0 1.0 | painted timber benches and posts |
| [kloofendal_48d_partly_cloudy_puresky](https://polyhaven.com/a/kloofendal_48d_partly_cloudy_puresky) | Poly Haven | `2k hdr` | 5,451,493 | `5244534e9cf5b606f2ff513aa00ddb161b0a4826ffd88a0d3bd03ac29247d198` | CC0 1.0 | daylight sky for hero renders |
| [overcast_soil_puresky](https://polyhaven.com/a/overcast_soil_puresky) | Poly Haven | `2k hdr` | 4,568,000 | `5414e1ac0c35e451d28595b2a2cba05e2ca301fdeb755b0a469408443093dafc` | CC0 1.0 | earlier overcast environment reference |
| [kloofendal_overcast_puresky](https://polyhaven.com/a/kloofendal_overcast_puresky) | Poly Haven | `2k hdr` | 4,335,717 | `312b1b04b7f10057a4f1418abc59d1166c8933cc93fc72051502edaf8d6b2fcd` | CC0 1.0 | active overcast Irish match-day skylight cubemap (`T_AshfieldOvercast`) |
| [island_tree_01](https://polyhaven.com/a/island_tree_01) | Poly Haven | `1k fbx` | 48,053,548 | `d4e941f8b98a12b0b96d6d1e62260dd435570410b3a56485375d82f25e7d2e17` | CC0 1.0 | mature perimeter broadleaf tree variant A (`SM_Tree_Broadleaf_A`) |
| [island_tree_02](https://polyhaven.com/a/island_tree_02) | Poly Haven | `1k fbx` | 32,256,636 | `0fb364a228a2b30f43b88a499df8afa282bb8d1f052de8a15a8692c6154d39d7` | CC0 1.0 | mature perimeter broadleaf tree variant B (`SM_Tree_Broadleaf_B`) |
| [Fabric030](https://ambientcg.com/a/Fabric030) | ambientCG | `2K-JPG` | 38,032,768 | `7fc77fde6203911713a2fa41fa54f41f400c2670f7f7a3f4d57567dfdbf733e8` | CC0 1.0 | athletic jersey, shorts, and sock knit micro-surface (`T_HurlerCloth`) |
| [Leather026](https://ambientcg.com/a/Leather026) | ambientCG | `2K-JPG` | 24,017,175 | `681d26d63912c849151266a087290a41c2fc5e95789c2cd6669f36c45d70efa6` | CC0 1.0 | boots and hurley grip leather micro-surface (`T_HurlerLeather`) |
<!-- END LEDGER -->

Rebuild the Unreal skylight cubemap with `Tools\ImportAshfieldSky.py` via `Tools\Invoke-UnrealPython.ps1`. It verifies the pinned HDR from `Saved\Stadium\downloads\hdri` before importing. The visible game sky is still Unreal atmosphere and volumetric clouds.

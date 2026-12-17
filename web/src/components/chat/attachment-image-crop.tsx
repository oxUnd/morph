import { type RefObject, useEffect, useEffectEvent } from "react";
import ReactCrop from "react-image-crop";
import "react-image-crop/dist/ReactCrop.css";
import { useMessages } from "@/i18n";
import { type Crop, fullCrop } from "@/lib/media-selection";

export default function AttachmentImageCrop({
  image,
  src,
  name,
  disabled,
  crop,
  onChange,
  onReady,
  onError,
}: {
  image: RefObject<HTMLImageElement | null>;
  src: string;
  name: string;
  disabled: boolean;
  crop: Crop;
  onChange: (crop: Crop) => void;
  onReady: () => void;
  onError: () => void;
}) {
  const t = useMessages();
  const loaded = useEffectEvent(onReady);
  useEffect(() => {
    if (src && image.current?.complete && image.current.naturalWidth) loaded();
  }, [image, src]);
  return (
    <div className="flex justify-center rounded-lg bg-muted p-2">
      <ReactCrop
        disabled={disabled}
        className="max-h-[52dvh]"
        crop={crop === fullCrop ? undefined : { ...crop, unit: "%" }}
        ruleOfThirds
        ariaLabels={{
          cropArea: t("chat.moveCrop"),
          nwDragHandle: t("chat.cropTopLeft"),
          nDragHandle: t("chat.cropTop"),
          neDragHandle: t("chat.cropTopRight"),
          eDragHandle: t("chat.cropRight"),
          seDragHandle: t("chat.cropBottomRight"),
          sDragHandle: t("chat.cropBottom"),
          swDragHandle: t("chat.cropBottomLeft"),
          wDragHandle: t("chat.cropLeft"),
        }}
        onChange={(_, { x, y, width, height }) => onChange({ x, y, width, height })}
        onDragEnd={() => {
          if (!crop.width || !crop.height) onChange(fullCrop);
        }}
      >
        <img
          ref={image}
          src={src || undefined}
          alt={t("chat.previewOf", { 0: name })}
          draggable={false}
          onLoad={onReady}
          onError={onError}
        />
      </ReactCrop>
    </div>
  );
}

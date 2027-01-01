#include "core/SkinPicker.h"
#include "core/PlayerSkin.h"
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

using Platform::SkinFile;
@interface MCSkinPicker : NSObject <UIDocumentPickerDelegate,UIAdaptivePresentationControllerDelegate> {
@public
    std::promise<SkinFile> completion;
}
@property(nonatomic,strong) MCSkinPicker *pending;
@end

@implementation MCSkinPicker
- (void)finish:(SkinFile)file {
    if(!self.pending) return;
    completion.set_value(std::move(file));
    self.pending=nil;
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)picker {
    [self finish:SkinFile{}];
}
- (void)presentationControllerDidDismiss:(UIPresentationController *)controller {
    [self finish:SkinFile{}];
}
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    SkinFile file;
    file.status=SkinFile::Status::Failed;
    NSURL *url=urls.firstObject;
    if(url) {
        NSInputStream *stream=[NSInputStream inputStreamWithURL:url];
        [stream open];
        file.bytes.resize(Skins::MaxFile+1);
        size_t n=0;
        while(n<file.bytes.size()) {
            NSInteger count=[stream read:file.bytes.data()+n maxLength:file.bytes.size()-n];
            if(count<0) break;
            if(!count) {
                file.status=SkinFile::Status::Selected;
                file.bytes.resize(n);
                break;
            }
            n+=static_cast<size_t>(count);
        }
        [stream close];
        // The picker requested a temporary copy. Never remove the user's original.
    }
    [self finish:std::move(file)];
}
@end

std::future<SkinFile> Platform::pickSkin() {
    MCSkinPicker *delegate=[MCSkinPicker new];
    auto result=delegate->completion.get_future();
    delegate.pending=delegate;
    dispatch_async(dispatch_get_main_queue(),^{
        UIViewController *root=nil;
        for(UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
            if(scene.activationState!=UISceneActivationStateForegroundActive ||
               ![scene isKindOfClass:UIWindowScene.class]) continue;
            for(UIWindow *window in ((UIWindowScene *)scene).windows)
                if(window.isKeyWindow) root=window.rootViewController;
        }
        if(!root || root.presentedViewController) {
            [delegate finish:SkinFile{SkinFile::Status::Unavailable,{}}];
            return;
        }
        UIDocumentPickerViewController *picker=[[UIDocumentPickerViewController alloc]
            initForOpeningContentTypes:@[UTTypePNG] asCopy:YES];
        picker.delegate=delegate;
        picker.presentationController.delegate=delegate;
        [root presentViewController:picker animated:YES completion:nil];
    });
    return result;
}
